//! The accelerometer, through IIO. Most drivers give each axis in a file
//! (in_accel_x_raw). Some, like sensors behind a DSP, only stream samples
//! through the IIO buffer: then each reading switches the buffer on, takes one
//! sample and switches it off, so nothing streams between two readings.

use std::path::{Path, PathBuf};

pub struct Accel {
    pub dir: PathBuf,
    pub buffered: bool,
}

/// The first accelerometer; one with plain files wins over a buffered one
pub fn find() -> Option<Accel> {
    let dirs: Vec<PathBuf> = std::fs::read_dir("/sys/bus/iio/devices").ok()?.flatten().map(|e| e.path()).collect();
    if let Some(d) = dirs.iter().find(|p| p.join("in_accel_x_raw").exists()) {
        return Some(Accel { dir: d.clone(), buffered: false });
    }
    let d = dirs.into_iter().find(|p| p.join("scan_elements/in_accel_x_en").exists())?;
    Some(Accel { dir: d, buffered: true })
}

impl Accel {
    /// x, y, z as the driver counts them (no scale, no mount matrix)
    pub fn read(&self) -> Option<[f32; 3]> {
        if self.buffered {
            return read_buffered(&self.dir);
        }
        let axis = |a: &str| std::fs::read_to_string(self.dir.join(format!("in_accel_{a}_raw"))).ok()?.trim().parse::<f32>().ok();
        Some([axis("x")?, axis("y")?, axis("z")?])
    }
}

/// One value in a buffer record (scan_elements/*_index and *_type)
#[cfg(feature = "native")]
struct Element {
    name: String,
    index: u32,
    big: bool,
    signed: bool,
    real: u32,
    shift: u32,
    /// bytes of one value, and of the element with its repeats
    one: usize,
    len: usize,
}

/// "le:s32/32>>0", or "le:s16/16X4>>0" with repeats
#[cfg(feature = "native")]
fn element(name: &str, index: u32, kind: &str) -> Option<Element> {
    let (endian, rest) = kind.trim().split_once(':')?;
    let signed = rest.starts_with('s');
    let (real, rest) = rest.get(1..)?.split_once('/')?;
    let (storage, shift) = rest.split_once(">>")?;
    let (storage, repeat) = storage.split_once('X').unwrap_or((storage, "1"));
    let real: u32 = real.parse().ok()?;
    let one = storage.parse::<usize>().ok()? / 8;
    let shift: u32 = shift.parse().ok()?;
    let len = one * repeat.parse::<usize>().ok()?;
    if !(1..=8).contains(&one) || len == 0 || real == 0 || real > 64 || shift > 63 {
        return None;
    }
    Some(Element { name: name.into(), index, big: endian == "be", signed, real, shift, one, len })
}

#[cfg(feature = "native")]
fn value(e: &Element, bytes: &[u8]) -> f32 {
    let add = |v: u64, b: &u8| (v << 8) | *b as u64;
    let v = if e.big { bytes.iter().fold(0, add) } else { bytes.iter().rev().fold(0, add) };
    let v = v >> e.shift;
    let unused = 64 - e.real;
    if e.signed {
        (((v << unused) as i64) >> unused) as f32
    } else {
        ((v << unused) >> unused) as f32
    }
}

/// x, y, z from the first record in `data`. The record holds every enabled
/// element in index order, each aligned to its own size
#[cfg(feature = "native")]
fn decode(elements: &[Element], data: &[u8]) -> Option<[f32; 3]> {
    let mut at = 0;
    let mut out = [None; 3];
    for e in elements {
        at = (at + e.len - 1) / e.len * e.len;
        for (i, axis) in ["in_accel_x", "in_accel_y", "in_accel_z"].iter().enumerate() {
            if e.name == *axis {
                out[i] = Some(value(e, data.get(at..at + e.one)?));
            }
        }
        at += e.len;
    }
    Some([out[0]?, out[1]?, out[2]?])
}

#[cfg(feature = "native")]
fn enabled_elements(scan: &Path) -> Option<Vec<Element>> {
    let read = |f: String| std::fs::read_to_string(scan.join(f)).ok();
    let mut v = Vec::new();
    for entry in std::fs::read_dir(scan).ok()?.flatten() {
        let file = entry.file_name().to_string_lossy().into_owned();
        let Some(name) = file.strip_suffix("_en") else { continue };
        if read(file.clone())?.trim() != "1" {
            continue;
        }
        let index = read(format!("{name}_index"))?.trim().parse().ok()?;
        v.push(element(name, index, &read(format!("{name}_type"))?)?);
    }
    v.sort_by_key(|e| e.index);
    Some(v)
}

#[cfg(feature = "native")]
fn read_buffered(dir: &Path) -> Option<[f32; 3]> {
    use std::io::Read;
    use std::os::fd::AsRawFd;
    use std::os::unix::fs::OpenOptionsExt;

    // The node opens only once at a time: if this works nobody else is
    // reading, and a buffer found on is a leftover that is safe to switch off
    let node = Path::new("/dev").join(dir.file_name()?);
    let mut dev = std::fs::OpenOptions::new().read(true).custom_flags(libc::O_NONBLOCK).open(node).ok()?;
    let enable = dir.join("buffer/enable");
    let _ = std::fs::write(&enable, "0");
    let scan = dir.join("scan_elements");
    for a in ["x", "y", "z"] {
        std::fs::write(scan.join(format!("in_accel_{a}_en")), "1").ok()?;
    }
    let elements = enabled_elements(&scan)?;
    std::fs::write(&enable, "1").ok()?;
    let mut data = [0u8; 512];
    let mut wait = libc::pollfd { fd: dev.as_raw_fd(), events: libc::POLLIN, revents: 0 };
    // SAFETY: one valid pollfd, and its file stays open during the call
    let got = if unsafe { libc::poll(&mut wait, 1, 1000) } > 0 { dev.read(&mut data).unwrap_or(0) } else { 0 };
    let _ = std::fs::write(&enable, "0");
    decode(&elements, &data[..got])
}

#[cfg(not(feature = "native"))]
fn read_buffered(_dir: &Path) -> Option<[f32; 3]> {
    None
}

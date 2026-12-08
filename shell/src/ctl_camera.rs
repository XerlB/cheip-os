//! Camera screen. The shell knows nothing about the sensors: a device that has
//! cameras ships a helper that sends preview frames and takes the pictures.
//!
//!   helper rear|front          (then reads "shot" lines on stdin)
//!   stdout: "F <w> <h>\n" + w*h*3 bytes RGB | "S <path>\n" | "E <message>\n"
use crate::controller::{ui_handle, Shared};
use crate::*;
use slint::ComponentHandle;
use std::cell::RefCell;
use std::io::{BufRead, BufReader, Read, Write};
use std::path::Path;
use std::process::{Child, ChildStdin, Command, Stdio};
use std::sync::atomic::{AtomicBool, AtomicU32, Ordering};
use std::sync::Arc;
use std::time::Duration;

const HELPER: &str = "/usr/libexec/cheip/cheip-camera";

/// Which helper run is current: frames of an older one are dropped
static RUN: AtomicU32 = AtomicU32::new(0);

thread_local! {
    static PROC: RefCell<Option<(Child, ChildStdin)>> = const { RefCell::new(None) };
}

pub fn available() -> bool {
    Path::new(HELPER).exists()
}

fn stop(ui: &AppWindow) {
    RUN.fetch_add(1, Ordering::SeqCst);
    PROC.with(|p| {
        if let Some((mut child, stdin)) = p.borrow_mut().take() {
            drop(stdin); // end of input: the helper stops the sensor and exits
            std::thread::spawn(move || {
                for _ in 0..30 {
                    if !matches!(child.try_wait(), Ok(None)) {
                        return;
                    }
                    std::thread::sleep(Duration::from_millis(100));
                }
                let _ = child.kill();
                let _ = child.wait();
            });
        }
    });
    ui.global::<Cam>().set_has_frame(false);
}

fn start(ui: &AppWindow) {
    stop(ui);
    let cam = ui.global::<Cam>();
    let side = if cam.get_front() { "front" } else { "rear" };
    let child = Command::new(HELPER).arg(side).stdin(Stdio::piped()).stdout(Stdio::piped()).spawn();
    let Ok(mut child) = child else {
        cam.set_status("The camera could not start".into());
        return;
    };
    let (Some(stdin), Some(stdout)) = (child.stdin.take(), child.stdout.take()) else { return };
    cam.set_status("Starting…".into());
    let run = RUN.load(Ordering::SeqCst);
    std::thread::spawn(move || read_helper(stdout, run));
    PROC.with(|p| *p.borrow_mut() = Some((child, stdin)));
}

fn on_ui(run: u32, f: impl FnOnce(&AppWindow) + Send + 'static) {
    let _ = slint::invoke_from_event_loop(move || {
        if RUN.load(Ordering::SeqCst) != run {
            return;
        }
        if let Some(ui) = ui_handle() {
            f(&ui);
        }
    });
}

fn read_helper(out: impl Read, run: u32) {
    let mut out = BufReader::new(out);
    // a frame is waiting to be shown: drop new ones until it is. One flag per
    // run, or a late frame of the camera just left would block the new one
    let pending = Arc::new(AtomicBool::new(false));
    let mut line = String::new();
    loop {
        line.clear();
        if out.read_line(&mut line).unwrap_or(0) == 0 || RUN.load(Ordering::SeqCst) != run {
            return;
        }
        let (tag, rest) = line.trim_end().split_once(' ').unwrap_or((line.trim_end(), ""));
        match tag {
            "F" => {
                let mut it = rest.split(' ').filter_map(|v| v.parse::<u32>().ok());
                let (Some(w), Some(h)) = (it.next(), it.next()) else { return };
                if w == 0 || h == 0 || w > 4096 || h > 4096 {
                    return;
                }
                let mut buf = slint::SharedPixelBuffer::<slint::Rgb8Pixel>::new(w, h);
                if out.read_exact(buf.make_mut_bytes()).is_err() {
                    return;
                }
                if !pending.swap(true, Ordering::SeqCst) {
                    let pending = pending.clone();
                    on_ui(run, move |ui| {
                        let cam = ui.global::<Cam>();
                        cam.set_frame(slint::Image::from_rgb8(buf));
                        cam.set_has_frame(true);
                        cam.set_status("".into());
                        pending.store(false, Ordering::SeqCst);
                    });
                }
            }
            "S" => {
                let name = Path::new(rest).file_name().map(|n| n.to_string_lossy().into_owned()).unwrap_or_default();
                on_ui(run, move |ui| ui.global::<Cam>().set_status(format!("Saved {name}").into()));
            }
            "E" => {
                let msg = rest.to_string();
                on_ui(run, move |ui| ui.global::<Cam>().set_status(msg.into()));
            }
            _ => {}
        }
    }
}

pub fn wire(ui: &AppWindow, _st: &Shared) {
    if !available() {
        return;
    }
    let cam = ui.global::<Cam>();
    cam.set_available(true);

    let weak = ui.as_weak();
    cam.on_flip(move || {
        if let Some(ui) = weak.upgrade() {
            let cam = ui.global::<Cam>();
            cam.set_front(!cam.get_front());
            start(&ui);
        }
    });
    let weak = ui.as_weak();
    cam.on_shoot(move || {
        let Some(ui) = weak.upgrade() else { return };
        PROC.with(|p| {
            if let Some((_, stdin)) = p.borrow_mut().as_mut() {
                if writeln!(stdin, "shot").and_then(|_| stdin.flush()).is_ok() {
                    ui.global::<Cam>().set_status("Hold still…".into());
                }
            }
        });
    });

    // The sensor runs only while the camera is the app on a lit screen
    let weak = ui.as_weak();
    let timer = slint::Timer::default();
    timer.start(slint::TimerMode::Repeated, Duration::from_millis(300), move || {
        let Some(ui) = weak.upgrade() else { return };
        // app-id stays after the app closes: it must also be open, and in front
        let sh = ui.global::<Shell>();
        let wanted = sh.get_app_open() && sh.get_app_id() == "camera" && sh.get_screen() == ScreenId::Home && !sh.get_screen_off();
        let running = PROC.with(|p| p.borrow().is_some());
        if wanted && !running {
            start(&ui);
        } else if !wanted && running {
            stop(&ui);
        }
    });
    std::mem::forget(timer); // lives as long as the shell
}

//! TV remote. The shell knows nothing about the infrared hardware or the TV
//! codes: a device that has a blaster ships a helper that holds both.
//!
//!   helper list                  brand names, one per line
//!   helper send <brand> <key>    key: power volup voldown mute chup chdown
//!                                (error message on stderr)
use crate::controller::{model, ui_handle, Shared};
use crate::*;
use slint::{ComponentHandle, Model, SharedString};
use std::path::Path;
use std::process::Command;
use std::sync::atomic::{AtomicBool, Ordering};

const HELPER: &str = "/usr/libexec/cheip/cheip-ir";

/// A code is on its way: presses in the meantime are dropped, not queued
static BUSY: AtomicBool = AtomicBool::new(false);

pub fn available() -> bool {
    Path::new(HELPER).exists()
}

fn send(brand: String, key: String) {
    if BUSY.swap(true, Ordering::SeqCst) {
        return;
    }
    std::thread::spawn(move || {
        let status = match Command::new(HELPER).args(["send", &brand, &key]).output() {
            Ok(o) if o.status.success() => String::new(),
            Ok(o) => String::from_utf8_lossy(&o.stderr).trim().lines().last().unwrap_or("Could not send").to_string(),
            Err(_) => "Could not send".into(),
        };
        BUSY.store(false, Ordering::SeqCst);
        let _ = slint::invoke_from_event_loop(move || {
            if let Some(ui) = ui_handle() {
                ui.global::<Remote>().set_status(status.into());
            }
        });
    });
}

pub fn wire(ui: &AppWindow, st: &Shared) {
    if !available() {
        return;
    }
    let remote = ui.global::<Remote>();

    // the brands, and the one used last time
    let saved = st.borrow().store.data.prefs.get("remote_brand").cloned().unwrap_or_default();
    std::thread::spawn(move || {
        let Ok(out) = Command::new(HELPER).arg("list").output() else { return };
        let names: Vec<String> = String::from_utf8_lossy(&out.stdout).lines().map(String::from).collect();
        let _ = slint::invoke_from_event_loop(move || {
            let Some(ui) = ui_handle() else { return };
            let remote = ui.global::<Remote>();
            let current = names.iter().position(|n| *n == saved).unwrap_or(0);
            remote.set_brands(model(names.into_iter().map(SharedString::from).collect()));
            remote.set_brand(current as i32);
        });
    });

    let state = st.clone();
    let weak = ui.as_weak();
    remote.on_pick(move |i| {
        let Some(ui) = weak.upgrade() else { return };
        let Some(name) = ui.global::<Remote>().get_brands().row_data(i as usize) else { return };
        let mut s = state.borrow_mut();
        s.store.data.prefs.insert("remote_brand".into(), name.to_string());
        s.store.save();
    });
    let weak = ui.as_weak();
    remote.on_send(move |key| {
        let Some(ui) = weak.upgrade() else { return };
        let remote = ui.global::<Remote>();
        if let Some(brand) = remote.get_brands().row_data(remote.get_brand() as usize) {
            send(brand.to_string(), key.to_string());
        }
    });
}

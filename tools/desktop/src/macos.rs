//! SwiftUI receives an immutable snapshot. No Rust pointer crosses an event-loop turn.
use crate::{
    app::{App, Event, Language},
    card::Location,
};
use anyhow::{Result, bail};
use std::{
    cell::RefCell,
    ffi::{CStr, CString, c_char},
    os::unix::fs::MetadataExt,
    path::Path,
    process::ExitCode,
};

unsafe extern "C" {
    fn z7_launch();
    fn z7_location(path: *const c_char) -> i32;
}

pub fn run() -> ExitCode {
    // SAFETY: invoked once, on the main thread before any workers start.
    unsafe { z7_launch() };
    ExitCode::SUCCESS
}

pub fn directory_info(path: &Path) -> Result<(Location, (u64, u64))> {
    let path = path.canonicalize()?;
    let meta = path.metadata()?;
    let text = CString::new(path.as_os_str().as_encoded_bytes())?;
    // SAFETY: Swift consumes this NUL-terminated path within the call.
    let location = match unsafe { z7_location(text.as_ptr()) } {
        0 => Location::Folder,
        1 => Location::Card,
        2 => Location::OtherRoot,
        _ => bail!("Cannot read the volume / 无法读取卷信息"),
    };
    Ok((location, (meta.dev(), meta.ino())))
}

thread_local! {
    static MODEL: RefCell<(App, CString)> = RefCell::new((App::new(Language::English), CString::default()));
}

/// Main-thread only. Swift copies the result before making another call.
/// A null input polls active workers. A null output means no redraw is needed.
#[unsafe(no_mangle)]
unsafe extern "C" fn z7_event(input: *const c_char) -> *const c_char {
    MODEL.with_borrow_mut(|(app, buffer)| {
        if input.is_null() {
            if !app.poll() {
                return std::ptr::null();
            }
        } else {
            // SAFETY: the Swift bridge passes the event with String.withCString.
            let data = unsafe { CStr::from_ptr(input) }.to_bytes();
            let Ok(event) = serde_json::from_slice::<Event>(data) else {
                return std::ptr::null();
            };
            app.dispatch(event);
        }
        let bytes = serde_json::to_vec(&app.view()).expect("serialize desktop view");
        *buffer = CString::new(bytes).expect("JSON cannot contain raw NUL");
        buffer.as_ptr()
    })
}

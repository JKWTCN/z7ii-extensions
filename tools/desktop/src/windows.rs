//! Native Win32 host. All HWND access stays on the thread running the message loop.
use crate::{
    app::{Action, App, Event, Language},
    card::Location,
    ui::{Button, Picker, View},
};
use anyhow::{Result, ensure};
use raw_window_handle::{
    DisplayHandle, HandleError, HasDisplayHandle, HasWindowHandle, Win32WindowHandle, WindowHandle,
};
use std::{
    cell::RefCell,
    ffi::OsString,
    fs::{self, OpenOptions},
    io,
    num::NonZeroIsize,
    os::windows::{
        ffi::{OsStrExt, OsStringExt},
        fs::OpenOptionsExt,
        io::AsRawHandle,
    },
    path::{Path, PathBuf},
    process::ExitCode,
    ptr::{null, null_mut},
};
use windows_sys::Win32::{
    Foundation::*,
    Graphics::Gdi::*,
    Storage::FileSystem::*,
    System::{
        Console::*, LibraryLoader::GetModuleHandleW, SystemServices::FILE_READ_ONLY_VOLUME,
        WindowsProgramming::DRIVE_REMOVABLE,
    },
    UI::{
        Controls::{DRAWITEMSTRUCT, InitCommonControls},
        HiDpi::{GetDpiForSystem, GetDpiForWindow},
        Input::KeyboardAndMouse::*,
        Shell::{DragAcceptFiles, DragFinish, DragQueryFileW, HDROP, ShellExecuteW},
        WindowsAndMessaging::*,
    },
};

#[path = "windows/controls.rs"]
mod controls;
use controls::{Control, Fonts, Handler};

fn wide(text: &str) -> Vec<u16> {
    text.encode_utf16().chain([0]).collect()
}

pub fn attach_console() {
    // Preserve pipes supplied by PowerShell or a caller capturing JSON.
    unsafe {
        if GetStdHandle(STD_OUTPUT_HANDLE).is_null() {
            AttachConsole(ATTACH_PARENT_PROCESS);
        }
    }
}

pub fn directory_info(path: &Path) -> Result<(Location, (u64, u64))> {
    let path = path.canonicalize()?;
    let directory = OpenOptions::new()
        .read(true)
        .custom_flags(FILE_FLAG_BACKUP_SEMANTICS)
        .open(&path)?;
    let mut info = BY_HANDLE_FILE_INFORMATION::default();
    // SAFETY: directory remains open throughout the query. All buffers are writable and sized in WCHARs.
    unsafe {
        if GetFileInformationByHandle(directory.as_raw_handle(), &mut info) == 0 {
            return Err(io::Error::last_os_error().into());
        }
        ensure!(
            info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY != 0,
            "Expected a folder"
        );
        let identity = (
            u64::from(info.dwVolumeSerialNumber),
            (u64::from(info.nFileIndexHigh) << 32) | u64::from(info.nFileIndexLow),
        );
        if path.parent().is_some() {
            return Ok((Location::Folder, identity));
        }
        let root: Vec<_> = path.as_os_str().encode_wide().chain([0]).collect();
        let mut flags = 0;
        let mut format = [0u16; 64];
        if GetDriveTypeW(root.as_ptr()) != DRIVE_REMOVABLE
            || GetVolumeInformationW(
                root.as_ptr(),
                null_mut(),
                0,
                null_mut(),
                null_mut(),
                &mut flags,
                format.as_mut_ptr(),
                format.len() as u32,
            ) == 0
        {
            return Ok((Location::OtherRoot, identity));
        }
        let name = String::from_utf16_lossy(
            &format[..format.iter().position(|&v| v == 0).unwrap_or(format.len())],
        );
        let location = if flags & FILE_READ_ONLY_VOLUME == 0
            && matches!(name.to_ascii_uppercase().as_str(), "EXFAT" | "FAT32")
        {
            Location::Card
        } else {
            Location::OtherRoot
        };
        Ok((location, identity))
    }
}

struct Owner(HWND);
impl HasWindowHandle for Owner {
    fn window_handle(&self) -> Result<WindowHandle<'_>, HandleError> {
        let hwnd = NonZeroIsize::new(self.0 as isize).ok_or(HandleError::Unavailable)?;
        // SAFETY: the owner is the live main window, borrowed for a synchronous dialog on its thread.
        Ok(unsafe { WindowHandle::borrow_raw(Win32WindowHandle::new(hwnd).into()) })
    }
}
impl HasDisplayHandle for Owner {
    fn display_handle(&self) -> Result<DisplayHandle<'_>, HandleError> {
        Ok(DisplayHandle::windows())
    }
}

fn choose(hwnd: HWND, picker: &Picker) -> Option<Vec<PathBuf>> {
    let mut dialog = rfd::FileDialog::new()
        .set_parent(&Owner(hwnd))
        .set_title(picker.title);
    if !picker.extensions.is_empty() {
        dialog = dialog.add_filter(
            picker.extensions.join(", ").to_uppercase(),
            &picker.extensions,
        );
    }
    if picker.folder {
        dialog.pick_folder().map(|p| vec![p])
    } else if picker.multiple {
        dialog.pick_files()
    } else {
        dialog.pick_file().map(|p| vec![p])
    }
}

fn language_file() -> Option<PathBuf> {
    Some(
        PathBuf::from(std::env::var_os("APPDATA")?)
            .join("Z7II Tools")
            .join("language"),
    )
}

fn language(index: usize) -> Language {
    use build_master::language::Language as Locale;
    if index == 2 || (index == 0 && Locale::system() == Locale::Chinese) {
        Language::Chinese
    } else {
        Language::English
    }
}

const LANGUAGES: [&str; 3] = ["System / 跟随系统", "English", "简体中文"];
const LANG_BASE: usize = 100;
const TAB_BASE: usize = 200;
const CONTROL_BASE: usize = 1000;

struct Window {
    hwnd: HWND,
    app: App,
    language: usize,
    fonts: Fonts,
    children: Vec<Control>,
    scroll: i32,
    max_scroll: i32,
    polling: bool,
}

impl Window {
    fn create(hwnd: HWND) -> Self {
        let language = language_file()
            .and_then(|p| fs::read_to_string(p).ok())
            .and_then(|s| s.parse::<usize>().ok())
            .filter(|&n| n < LANGUAGES.len())
            .unwrap_or(0);
        let mut window = Self {
            hwnd,
            app: App::new(self::language(language)),
            language,
            fonts: Fonts::new(unsafe { GetDpiForWindow(hwnd) }),
            children: vec![],
            scroll: 0,
            max_scroll: 0,
            polling: false,
        };
        window.menu();
        window.render();
        window
    }

    fn menu(&self) {
        let view = self.app.view();
        unsafe {
            let old = GetMenu(self.hwnd);
            let menu = CreateMenu();
            let tools = CreatePopupMenu();
            for (i, tab) in view.tabs.iter().enumerate() {
                let title = format!("{}\tCtrl+{}", tab.title, i + 1);
                AppendMenuW(tools, MF_STRING, TAB_BASE + i, wide(&title).as_ptr());
            }
            AppendMenuW(
                menu,
                MF_POPUP,
                tools as usize,
                wide(view.tools_menu).as_ptr(),
            );
            let languages = CreatePopupMenu();
            for (i, label) in LANGUAGES.iter().enumerate() {
                let check = if self.language == i {
                    MF_CHECKED
                } else {
                    MF_UNCHECKED
                };
                AppendMenuW(
                    languages,
                    MF_STRING | check,
                    LANG_BASE + i,
                    wide(label).as_ptr(),
                );
            }
            AppendMenuW(
                menu,
                MF_POPUP,
                languages as usize,
                wide("Language / 语言").as_ptr(),
            );
            SetMenu(self.hwnd, menu);
            if !old.is_null() {
                DestroyMenu(old);
            }
        }
    }

    fn dispatch(&mut self, event: Event) {
        if event.action == Action::Tab {
            self.scroll = 0;
        }
        self.app.dispatch(event);
        if self.app.review.is_some()
            && let Some(review) = self.app.view().review
        {
            let ok = unsafe {
                MessageBoxW(
                    self.hwnd,
                    wide(&review.message).as_ptr(),
                    wide(&review.title).as_ptr(),
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2,
                ) == IDYES
            };
            self.app.dispatch(Event::new(Action::Confirm, u8::from(ok)));
        }
        self.render();
    }

    fn click(&mut self, button: Button) {
        if !button.enabled {
            return;
        }
        if button.action == Action::Open {
            if let Some(path) = &self.app.sessions[self.app.selected].result {
                let path: Vec<_> = path.as_os_str().encode_wide().chain([0]).collect();
                unsafe {
                    ShellExecuteW(
                        self.hwnd,
                        null(),
                        path.as_ptr(),
                        null(),
                        null(),
                        SW_SHOWNORMAL,
                    );
                }
            }
            return;
        }
        let mut event = Event::new(button.action, "");
        if let Some(picker) = &button.picker {
            let Some(paths) = choose(self.hwnd, picker) else {
                return;
            };
            event.paths = paths;
        }
        self.dispatch(event);
    }

    fn command(&mut self, id: usize, code: u32, source: HWND) {
        if (LANG_BASE..LANG_BASE + LANGUAGES.len()).contains(&id) {
            self.language = id - LANG_BASE;
            if let Some(path) = language_file() {
                let _ = fs::create_dir_all(path.parent().unwrap());
                let _ = fs::write(path, self.language.to_string());
            }
            self.dispatch(Event::new(
                Action::Language,
                u8::from(language(self.language) == Language::Chinese),
            ));
            self.menu();
        } else if (TAB_BASE..TAB_BASE + self.app.sessions.len()).contains(&id) {
            self.dispatch(Event::new(Action::Tab, id - TAB_BASE));
        } else if id == IDOK as usize {
            self.shortcut(false);
        } else if let Some(child) = id
            .checked_sub(CONTROL_BASE)
            .and_then(|n| self.children.get(n))
            && child.hwnd == source
            && child.enabled
        {
            match child.handler.clone() {
                Handler::Button(button) if code == BN_CLICKED => self.click(button),
                Handler::Select(action, value) if code == BN_CLICKED => {
                    self.dispatch(Event::new(action, value))
                }
                Handler::Toggle(action) if code == BN_CLICKED => {
                    let checked = unsafe { SendMessageW(source, BM_GETCHECK, 0, 0) };
                    self.dispatch(Event::new(action, checked));
                }
                Handler::Edit(action) if code == EN_CHANGE => {
                    let text = controls::text(source);
                    self.dispatch(Event::new(action, text));
                }
                Handler::Combo(action) if code == CBN_SELCHANGE => {
                    let index = unsafe { SendMessageW(source, CB_GETCURSEL, 0, 0) };
                    self.dispatch(Event::new(action, index));
                }
                _ => {}
            }
        }
    }

    fn shortcut(&mut self, open: bool) {
        for child in &self.children {
            if let Handler::Button(button) = &child.handler
                && child.enabled
                && if open {
                    button.action == Action::Input
                        && button.picker.as_ref().is_some_and(|p| !p.folder)
                } else {
                    button.primary
                }
            {
                self.click(button.clone());
                break;
            }
        }
    }

    fn render(&mut self) {
        let view: View = self.app.view();
        let running = view.tabs.iter().any(|t| t.busy);
        if running != self.polling {
            unsafe {
                if running {
                    SetTimer(self.hwnd, 1, 100, None);
                } else {
                    KillTimer(self.hwnd, 1);
                }
            }
            self.polling = running;
        }
        controls::render(self, &view);
    }

    fn scroll(&mut self, value: i32) {
        let next = value.clamp(0, self.max_scroll);
        if next != self.scroll {
            self.scroll = next;
            self.render();
        }
    }

    fn receive_drop(&mut self, drop: HDROP) {
        let mut event = Event::new(Action::Input, "");
        // SAFETY: WM_DROPFILES transfers this HDROP to us until DragFinish.
        unsafe {
            for index in 0..DragQueryFileW(drop, u32::MAX, null_mut(), 0) {
                let size = DragQueryFileW(drop, index, null_mut(), 0);
                let mut data = vec![0; size as usize + 1];
                DragQueryFileW(drop, index, data.as_mut_ptr(), size + 1);
                event
                    .paths
                    .push(OsString::from_wide(&data[..size as usize]).into());
            }
            DragFinish(drop);
        }
        self.dispatch(event);
    }
}

thread_local! { static WINDOW: RefCell<Option<Window>> = const { RefCell::new(None) }; }

unsafe extern "system" fn procedure(hwnd: HWND, msg: u32, w: WPARAM, l: LPARAM) -> LRESULT {
    // SAFETY: pointers in these messages are supplied by user32 for the duration of this callback.
    unsafe {
        match msg {
            WM_DESTROY => {
                PostQuitMessage(0);
                return 0;
            }
            WM_GETMINMAXINFO => {
                let dpi = GetDpiForWindow(hwnd).max(96) as i32;
                (*(l as *mut MINMAXINFO)).ptMinTrackSize = POINT {
                    x: 815 * dpi / 96,
                    y: 510 * dpi / 96,
                };
                return 0;
            }
            WM_CTLCOLORSTATIC => {
                SetBkMode(w as HDC, TRANSPARENT as i32);
                return GetSysColorBrush(COLOR_WINDOW) as isize;
            }
            WM_DPICHANGED => {
                let r = &*(l as *const RECT);
                SetWindowPos(
                    hwnd,
                    null_mut(),
                    r.left,
                    r.top,
                    r.right - r.left,
                    r.bottom - r.top,
                    SWP_NOACTIVATE | SWP_NOZORDER,
                );
            }
            _ => {}
        }
        // Setting native text, sizing and modal dialogs may synchronously re-enter this callback.
        // Suppress nested control notifications while a view update is in progress.
        let handled = WINDOW.with(|slot| {
            let Ok(mut guard) = slot.try_borrow_mut() else {
                return msg == WM_CLOSE;
            };
            let Some(window) = guard.as_mut() else {
                return false;
            };
            match msg {
                WM_DRAWITEM if l != 0 => {
                    return controls::draw_files(window, &*(l as *const DRAWITEMSTRUCT));
                }
                WM_CLOSE => {
                    let view = window.app.view();
                    if !view.tabs.iter().any(|t| t.busy) {
                        return false;
                    }
                    MessageBoxW(
                        hwnd,
                        wide(view.quit_warning).as_ptr(),
                        wide("Z7II Tools").as_ptr(),
                        MB_ICONINFORMATION,
                    );
                }
                WM_COMMAND => window.command(w & 0xffff, (w >> 16) as u32, l as HWND),
                WM_SIZE if w != SIZE_MINIMIZED as usize => window.render(),
                WM_DPICHANGED => {
                    let old =
                        std::mem::replace(&mut window.fonts, Fonts::new(GetDpiForWindow(hwnd)));
                    window.render();
                    drop(old);
                }
                WM_TIMER if w == 1 => {
                    if window.app.poll() {
                        window.render();
                    }
                }
                WM_DROPFILES => window.receive_drop(w as HDROP),
                WM_MOUSEWHEEL => window.scroll(window.scroll - (w >> 16) as i16 as i32 / 2),
                WM_VSCROLL if l == 0 => {
                    let pos = match (w & 0xffff) as i32 {
                        SB_LINEDOWN => window.scroll + 28,
                        SB_LINEUP => window.scroll - 28,
                        SB_PAGEDOWN => window.scroll + 260,
                        SB_PAGEUP => window.scroll - 260,
                        SB_THUMBTRACK | SB_THUMBPOSITION => (w >> 16) as i32,
                        _ => return false,
                    };
                    window.scroll(pos);
                }
                _ => return false,
            }
            true
        });
        if handled {
            // WM_DRAWITEM requires TRUE from the control's owner.
            (msg == WM_DRAWITEM) as LRESULT
        } else {
            DefWindowProcW(hwnd, msg, w, l)
        }
    }
}

fn create_window() -> Result<HWND> {
    // SAFETY: one native window and a message loop on the process main thread.
    unsafe {
        InitCommonControls();
        let module = GetModuleHandleW(null());
        let class = wide("Z7IITools");
        let wc = WNDCLASSW {
            lpfnWndProc: Some(procedure),
            hInstance: module,
            // MAKEINTRESOURCEW(1) selects the icon embedded by winresource.
            hIcon: LoadIconW(module, std::ptr::without_provenance(1)),
            hCursor: LoadCursorW(null_mut(), IDC_ARROW),
            hbrBackground: GetSysColorBrush(COLOR_WINDOW),
            lpszClassName: class.as_ptr(),
            ..Default::default()
        };
        if RegisterClassW(&wc) == 0 {
            return Err(io::Error::last_os_error().into());
        }
        let dpi = GetDpiForSystem() as i32;
        let hwnd = CreateWindowExW(
            WS_EX_COMPOSITED,
            class.as_ptr(),
            wide("Z7II Tools").as_ptr(),
            WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_VSCROLL,
            CW_USEDEFAULT,
            CW_USEDEFAULT,
            900 * dpi / 96,
            720 * dpi / 96,
            null_mut(),
            null_mut(),
            module,
            null(),
        );
        if hwnd.is_null() {
            return Err(io::Error::last_os_error().into());
        }
        DragAcceptFiles(hwnd, 1);
        WINDOW.with(|slot| {
            *slot.borrow_mut() = Some(Window::create(hwnd));
        });
        Ok(hwnd)
    }
}

fn start() -> Result<()> {
    let hwnd = create_window()?;
    unsafe {
        ShowWindow(hwnd, SW_SHOWNORMAL);
        let mut msg = MSG::default();
        loop {
            match GetMessageW(&mut msg, null_mut(), 0, 0) {
                -1 => return Err(io::Error::last_os_error().into()),
                0 => break,
                _ => {}
            }
            if msg.message == WM_KEYDOWN && GetKeyState(VK_CONTROL.into()) < 0 {
                match msg.wParam {
                    0x31..=0x35 => {
                        SendMessageW(hwnd, WM_COMMAND, TAB_BASE + msg.wParam - 0x31, 0);
                        continue;
                    }
                    0x4f => {
                        WINDOW.with_borrow_mut(|s| s.as_mut().unwrap().shortcut(true));
                        continue;
                    }
                    _ => {}
                }
            }
            if IsDialogMessageW(hwnd, &msg) == 0 {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        WINDOW.with_borrow_mut(|window| *window = None);
        Ok(())
    }
}

pub fn run() -> ExitCode {
    match start() {
        Ok(()) => ExitCode::SUCCESS,
        Err(error) => {
            unsafe {
                MessageBoxW(
                    null_mut(),
                    wide(&error.to_string()).as_ptr(),
                    wide("Z7II Tools").as_ptr(),
                    MB_ICONERROR,
                );
            }
            ExitCode::FAILURE
        }
    }
}

// Use real hidden HWNDs on the Windows runner. No interactive desktop, camera or dialogs required.
#[cfg(test)]
#[path = "windows/test_drop_area.rs"]
mod test_drop_area;

#[test]
fn native_controls_follow_tab_and_text_events() {
    let hwnd = create_window().unwrap();
    for i in [0, 2, 3, 4, 1] {
        unsafe {
            SendMessageW(hwnd, WM_COMMAND, TAB_BASE + i, 0);
        }
        WINDOW.with_borrow(|slot| {
            let window = slot.as_ref().unwrap();
            assert_eq!(window.app.selected, i);
            assert!(window.children.len() > 5);
            assert!(window.children.iter().all(|c| !c.hwnd.is_null()));
            assert!(
                window
                    .children
                    .iter()
                    .any(|c| matches!(c.handler, Handler::Files))
            );
        });
    }
    test_drop_area::check(hwnd);
    let editor = WINDOW.with_borrow(|slot| {
        slot.as_ref()
            .unwrap()
            .children
            .iter()
            .find(|c| matches!(c.handler, Handler::Edit(Action::Name)))
            .unwrap()
            .hwnd
    });
    unsafe {
        SetWindowTextW(editor, wide("Test LUT").as_ptr());
    }
    WINDOW.with_borrow(|slot| {
        let state = slot.as_ref().unwrap();
        assert_eq!(state.app.sessions[1].form.name, "Test LUT");
        assert!(state.children.iter().any(|child| child.hwnd == editor));
    });
    unsafe {
        DestroyWindow(hwnd);
    }
    WINDOW.with_borrow_mut(|slot| *slot = None);
}

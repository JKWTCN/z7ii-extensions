//! Map shared rows to themed common controls. Retain HWNDs across edits and progress
//! updates so focus, the caret, IME composition and keyboard navigation survive.
use super::*;
use crate::ui::Row;
use windows_sys::Win32::{
    System::SystemServices::{
        SS_CENTERIMAGE, SS_ENDELLIPSIS, SS_ETCHEDHORZ, SS_NOPREFIX, SS_OWNERDRAW, SS_PATHELLIPSIS,
    },
    UI::Controls::{EM_SCROLLCARET, EM_SETSEL, ODT_STATIC, SetScrollInfo},
};

pub(super) struct Fonts {
    dpi: i32,
    body: HFONT,
    heading: HFONT,
    strong: HFONT,
    icon: HFONT,
}

impl Fonts {
    pub fn new(dpi: u32) -> Self {
        let dpi = dpi.max(96) as i32;
        let font = |family: &str, size: i32, weight| unsafe {
            CreateFontW(
                -size * dpi / 96,
                0,
                0,
                0,
                weight,
                0,
                0,
                0,
                DEFAULT_CHARSET.into(),
                0,
                0,
                CLEARTYPE_QUALITY.into(),
                0,
                wide(family).as_ptr(),
            )
        };
        Self {
            dpi,
            body: font("Segoe UI", 15, 400),
            heading: font("Segoe UI", 26, 600),
            strong: font("Segoe UI", 15, 600),
            icon: font("Segoe MDL2 Assets", 24, 400),
        }
    }

    fn px(&self, n: i32) -> i32 {
        (n * self.dpi + 48) / 96
    }
    fn dip(&self, n: i32) -> i32 {
        n * 96 / self.dpi
    }
}

impl Drop for Fonts {
    fn drop(&mut self) {
        unsafe {
            for font in [self.body, self.heading, self.strong, self.icon] {
                DeleteObject(font);
            }
        }
    }
}

#[derive(Clone)]
pub(super) enum Handler {
    Label,
    Files,
    Button(Button),
    Select(Action, usize),
    Toggle(Action),
    Edit(Action),
    Combo(Action),
    Log,
}

pub(super) struct Control {
    pub hwnd: HWND,
    pub handler: Handler,
    pub enabled: bool,
    class: &'static str,
    style: u32,
    font: HFONT,
    text: String,
    options: Vec<String>,
    area: [i32; 4],
}

pub(super) fn text(hwnd: HWND) -> String {
    unsafe {
        let mut data = vec![0; GetWindowTextLengthW(hwnd) as usize + 1];
        let size = GetWindowTextW(hwnd, data.as_mut_ptr(), data.len() as i32);
        String::from_utf16_lossy(&data[..size as usize])
    }
}

// Keep a native STATIC for accessibility and hit testing. The surrounding
// window still accepts WM_DROPFILES and the adjacent buttons keep tab focus.
pub(super) fn draw_files(window: &Window, item: &DRAWITEMSTRUCT) -> bool {
    let Some(control) = window.children.iter().find(|c| c.hwnd == item.hwndItem) else {
        return false;
    };
    if item.CtlType != ODT_STATIC || !matches!(control.handler, Handler::Files) {
        return false;
    }
    let (title, detail) = control.text.split_once('\n').unwrap_or((&control.text, ""));
    let empty = detail.is_empty();
    let fonts = &window.fonts;
    let px = |n| fonts.px(n);
    let dc = item.hDC;
    let rect = item.rcItem;
    let mid = (rect.top + rect.bottom) / 2;
    // SAFETY: the static control lends this DC for WM_DRAWITEM. Restore its
    // original objects before releasing our pen. System brushes are borrowed.
    unsafe {
        let saved = SaveDC(dc);
        if saved == 0 {
            return false;
        }
        let accent = GetSysColor(COLOR_HOTLIGHT);
        let paper = GetSysColor(COLOR_WINDOW);
        let ink = GetSysColor(COLOR_WINDOWTEXT);
        let tint = |shift: u32| {
            let channel = |color: u32| (color >> shift) & 255;
            ((15 * channel(paper) + channel(accent)) / 16) << shift
        };
        FillRect(dc, &rect, GetSysColorBrush(COLOR_WINDOW));
        SelectObject(dc, GetStockObject(DC_BRUSH));
        SetDCBrushColor(dc, tint(0) | tint(8) | tint(16));
        SetBkMode(dc, TRANSPARENT as i32);
        let stroke = px(1);
        let pen = if empty {
            // CreatePen's built-in dashes become solid above one pixel.
            let dashes = [px(6) as u32, px(4) as u32];
            let brush = LOGBRUSH {
                lbStyle: BS_SOLID,
                lbColor: accent,
                lbHatch: 0,
            };
            ExtCreatePen(
                (PS_GEOMETRIC | PS_USERSTYLE | PS_ENDCAP_FLAT) as u32,
                stroke as u32,
                &brush,
                dashes.len() as u32,
                dashes.as_ptr(),
            )
        } else {
            CreatePen(PS_SOLID, stroke, accent)
        };
        SelectObject(dc, pen);
        RoundRect(
            dc,
            rect.left + stroke,
            rect.top + stroke,
            rect.right - stroke,
            rect.bottom - stroke,
            px(16),
            px(16),
        );

        let line = |text: &str, font, color, mut bounds: RECT, flags| {
            SelectObject(dc, font);
            SetTextColor(dc, color);
            DrawTextW(
                dc,
                wide(text).as_ptr(),
                -1,
                &mut bounds,
                DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | flags,
            );
        };
        // Segoe MDL2 Assets: Download and Document.
        line(
            if empty { "\u{e896}" } else { "\u{e8a5}" },
            fonts.icon,
            accent,
            RECT {
                left: rect.left + px(12),
                right: rect.left + px(48),
                ..rect
            },
            DT_CENTER,
        );
        let text = RECT {
            left: rect.left + px(58),
            right: rect.right - px(16),
            ..rect
        };
        let offset = if empty { 0 } else { px(12) };
        line(
            title,
            fonts.strong,
            ink,
            RECT {
                top: mid - offset - px(12),
                bottom: mid - offset + px(12),
                ..text
            },
            DT_END_ELLIPSIS,
        );
        if !empty {
            line(
                detail,
                fonts.body,
                ink,
                RECT {
                    top: mid,
                    bottom: mid + px(24),
                    ..text
                },
                DT_PATH_ELLIPSIS | DT_END_ELLIPSIS,
            );
        }
        RestoreDC(dc, saved);
        DeleteObject(pen);
    }
    true
}

struct Layout<'a> {
    window: &'a mut Window,
    dc: HDC,
    width: i32,
    cursor: usize,
    busy: bool,
}

impl Layout<'_> {
    fn measure(&self, label: &str, max_width: i32) -> (i32, i32) {
        let font = &self.window.fonts;
        let mut area = RECT {
            right: font.px(max_width),
            ..Default::default()
        };
        unsafe {
            let old = SelectObject(self.dc, font.body);
            DrawTextW(
                self.dc,
                wide(label).as_ptr(),
                -1,
                &mut area,
                DT_NOPREFIX | DT_CALCRECT | DT_WORDBREAK,
            );
            SelectObject(self.dc, old);
        }
        (font.dip(area.right) + 2, font.dip(area.bottom) + 4)
    }

    #[allow(clippy::too_many_arguments)]
    fn put(
        &mut self,
        class: &'static str,
        style: u32,
        label: &str,
        font: HFONT,
        area: [i32; 4],
        handler: Handler,
        enabled: bool,
    ) -> HWND {
        let i = self.cursor;
        self.cursor += 1;
        let controls = &mut self.window.children;
        // Keep native tab order: when a row changes shape, rebuild the suffix only.
        if controls
            .get(i)
            .is_some_and(|old| old.class != class || old.style != style)
        {
            for child in controls.drain(i..) {
                unsafe {
                    DestroyWindow(child.hwnd);
                }
            }
        }
        unsafe {
            if controls.len() == i {
                let hwnd = CreateWindowExW(
                    0,
                    wide(class).as_ptr(),
                    null(),
                    WS_CHILD | WS_VISIBLE | style,
                    0,
                    0,
                    1,
                    1,
                    self.window.hwnd,
                    (CONTROL_BASE + i) as HMENU,
                    GetModuleHandleW(null()),
                    null(),
                );
                controls.push(Control {
                    hwnd,
                    handler: Handler::Label,
                    enabled: true,
                    class,
                    style,
                    font: null_mut(),
                    text: String::new(),
                    options: vec![],
                    area: [0; 4],
                });
            }
            let child = &mut controls[i];
            let hwnd = child.hwnd;
            if child.text != label {
                if !matches!(handler, Handler::Edit(_)) || text(hwnd) != label {
                    SetWindowTextW(hwnd, wide(label).as_ptr());
                }
                if matches!(handler, Handler::Log) {
                    let end = GetWindowTextLengthW(hwnd);
                    SendMessageW(hwnd, EM_SETSEL, end as usize, end as isize);
                    // A new log starts at 1×1. Scroll once layout has sized it.
                    PostMessageW(hwnd, EM_SCROLLCARET, 0, 0);
                }
                child.text = label.into();
            }
            if child.font != font {
                SendMessageW(hwnd, WM_SETFONT, font as usize, 1);
                child.font = font;
            }
            if child.enabled != enabled {
                EnableWindow(hwnd, i32::from(enabled));
                child.enabled = enabled;
            }
            child.area = area;
            child.handler = handler;
            hwnd
        }
    }

    fn label(&mut self, label: &str, font: HFONT, style: u32, area: [i32; 4]) {
        self.put(
            "STATIC",
            SS_NOPREFIX | style,
            label,
            font,
            area,
            Handler::Label,
            true,
        );
    }

    fn separator(&mut self, y: i32) {
        self.label(
            "",
            self.window.fonts.body,
            SS_ETCHEDHORZ,
            [0, y, self.width, 2],
        );
    }

    fn buttons(&mut self, buttons: &[Button], y: i32, right: i32, height: i32) -> i32 {
        let widths: Vec<_> = buttons
            .iter()
            .map(|b| (self.measure(b.label, 400).0 + 28).max(78))
            .collect();
        let start = right - widths.iter().sum::<i32>() - 8 * buttons.len().saturating_sub(1) as i32;
        let mut x = start;
        for (button, width) in buttons.iter().zip(widths) {
            let style = if button.primary {
                BS_DEFPUSHBUTTON
            } else {
                BS_PUSHBUTTON
            };
            self.put(
                "BUTTON",
                WS_TABSTOP | style as u32,
                button.label,
                self.window.fonts.body,
                [x, y, width, height],
                Handler::Button(button.clone()),
                button.enabled && (!self.busy || button.action == Action::Cancel),
            );
            x += width + 8;
        }
        start
    }

    fn segment(
        &mut self,
        label: &str,
        action: Action,
        index: usize,
        checked: bool,
        area: [i32; 4],
    ) {
        let hwnd = self.put(
            "BUTTON",
            WS_TABSTOP | (BS_CHECKBOX | BS_PUSHLIKE) as u32,
            label,
            if checked {
                self.window.fonts.strong
            } else {
                self.window.fonts.body
            },
            area,
            Handler::Select(action, index),
            !self.busy || action == Action::Tab,
        );
        unsafe {
            SendMessageW(hwnd, BM_SETCHECK, usize::from(checked), 0);
        }
    }

    fn paragraph(&mut self, label: &str, y: i32, strong: bool) -> i32 {
        let w = self.width - 56;
        let height = self.measure(label, w - 10).1 + if strong { 20 } else { 0 };
        let font = if strong {
            self.window.fonts.strong
        } else {
            self.window.fonts.body
        };
        self.label(label, font, 0, [28, y, w, height]);
        height
    }

    fn row(&mut self, row: &Row, y: i32) -> i32 {
        let w = self.width - 56;
        let body = self.window.fonts.body;
        let strong = self.window.fonts.strong;
        match row {
            Row::Files {
                label,
                detail,
                buttons,
            } => {
                let height = 80;
                let left = self.buttons(buttons, y + (height - 34) / 2, self.width - 28, 34);
                // Keep both lines in the native control's accessible name.
                let caption = if detail.is_empty() {
                    label.clone()
                } else {
                    format!("{label}\n{detail}")
                };
                self.put(
                    "STATIC",
                    SS_OWNERDRAW,
                    &caption,
                    strong,
                    [28, y, left - 28 - 12, height],
                    Handler::Files,
                    true,
                );
                height
            }
            Row::Folder {
                label,
                value,
                button,
            } => {
                let left = self.buttons(std::slice::from_ref(button), y, w + 28, 32);
                self.label(label, strong, SS_CENTERIMAGE, [28, y, 120, 32]);
                self.label(
                    value,
                    body,
                    SS_CENTERIMAGE | SS_PATHELLIPSIS,
                    [154, y, left - 168, 32],
                );
                32
            }
            Row::Note { label, warning } => self.paragraph(label, y, *warning),
            Row::Toggle {
                action,
                label,
                checked,
                enabled,
            } => {
                let hwnd = self.put(
                    "BUTTON",
                    WS_TABSTOP | BS_AUTOCHECKBOX as u32,
                    label,
                    body,
                    [28, y, w, 24],
                    Handler::Toggle(*action),
                    *enabled && !self.busy,
                );
                unsafe {
                    SendMessageW(hwnd, BM_SETCHECK, usize::from(*checked), 0);
                }
                24
            }
            Row::Field {
                action,
                label,
                value,
                suffix,
            } => {
                self.label(label, body, SS_CENTERIMAGE, [28, y, 120, 28]);
                let sw = self.measure(suffix, 300).0.max(105);
                self.put(
                    "EDIT",
                    WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL as u32,
                    value,
                    body,
                    [154, y, w - 138 - sw, 28],
                    Handler::Edit(*action),
                    !self.busy,
                );
                self.label(suffix, body, SS_CENTERIMAGE, [28 + w - sw, y, sw, 28]);
                28
            }
            Row::Choice {
                action,
                label,
                options,
                selected,
                segmented,
            } => {
                if *segmented {
                    let width = w / options.len() as i32;
                    for (i, item) in options.iter().enumerate() {
                        self.segment(
                            item,
                            *action,
                            i,
                            i == *selected,
                            [28 + i as i32 * width, y, width, 34],
                        );
                    }
                    34
                } else {
                    self.label(label, body, SS_CENTERIMAGE, [28, y, 124, 28]);
                    let hwnd = self.put(
                        "COMBOBOX",
                        WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST as u32,
                        "",
                        body,
                        [154, y, w - 126, 260],
                        Handler::Combo(*action),
                        !self.busy,
                    );
                    let child = &mut self.window.children[self.cursor - 1];
                    unsafe {
                        if child.options != *options {
                            SendMessageW(hwnd, CB_RESETCONTENT, 0, 0);
                            for item in options {
                                SendMessageW(hwnd, CB_ADDSTRING, 0, wide(item).as_ptr() as isize);
                            }
                            child.options.clone_from(options);
                        }
                        SendMessageW(hwnd, CB_SETCURSEL, *selected, 0);
                    }
                    28
                }
            }
        }
    }

    fn draw(&mut self, view: &View, height: i32) -> i32 {
        let w = (self.width - 32) / view.tabs.len() as i32;
        for (i, tab) in view.tabs.iter().enumerate() {
            let title = if tab.busy {
                format!("{} …", tab.title)
            } else {
                tab.title.to_string()
            };
            self.segment(
                &title,
                Action::Tab,
                i,
                view.selected == i,
                [16 + i as i32 * w, 12, w - 2, 38],
            );
        }
        self.separator(62);
        self.label(
            view.heading,
            self.window.fonts.heading,
            SS_CENTERIMAGE,
            [28, 78, self.width - 56, 38],
        );
        let mut y = 120;
        y += self.paragraph(view.summary, y, false) + 18;
        // Keep long forms and their job actions in view at the default window size.
        let spacing = if view.rows.len() >= 7 { 5 } else { 13 };
        for row in &view.rows {
            y += self.row(row, y) + spacing;
        }
        let log_height = if view.log.is_empty() { 0 } else { 90 };
        let footer = (y + 7 + log_height).max(height - 66);
        if log_height > 0 {
            let lines = view.log.replace("\r\n", "\n").replace('\n', "\r\n");
            self.put(
                "EDIT",
                WS_TABSTOP
                    | WS_VSCROLL
                    | WS_BORDER
                    | (ES_READONLY | ES_MULTILINE | ES_AUTOVSCROLL) as u32,
                &lines,
                self.window.fonts.body,
                [28, footer - log_height, self.width - 56, 80],
                Handler::Log,
                true,
            );
        }
        self.separator(footer);
        let left = self.buttons(&view.buttons, footer + 16, self.width - 24, 34);
        let status = if view.failed {
            format!("⚠  {}", view.status)
        } else {
            view.status.clone()
        };
        self.label(
            &status,
            self.window.fonts.body,
            SS_CENTERIMAGE | SS_ENDELLIPSIS,
            [24, footer + 10, left - 36, 46],
        );
        footer + 66
    }
}

pub(super) fn render(window: &mut Window, view: &View) {
    // All controls belong to this root HWND and are destroyed with it.
    unsafe {
        let mut rect = RECT::default();
        GetClientRect(window.hwnd, &mut rect);
        let width = window.fonts.dip(rect.right);
        let height = window.fonts.dip(rect.bottom);
        let dc = GetDC(window.hwnd);
        let mut layout = Layout {
            window,
            dc,
            width,
            cursor: 0,
            busy: view.tabs[view.selected].busy,
        };
        let total = layout.draw(view, height);
        let end = layout.cursor;
        ReleaseDC(window.hwnd, dc);
        for child in window.children.drain(end..) {
            DestroyWindow(child.hwnd);
        }
        window.max_scroll = (total - height).max(0);
        window.scroll = window.scroll.min(window.max_scroll);
        let scroll = SCROLLINFO {
            cbSize: size_of::<SCROLLINFO>() as u32,
            fMask: SIF_PAGE | SIF_POS | SIF_RANGE,
            nMax: total - 1,
            nPage: height as u32,
            nPos: window.scroll,
            ..Default::default()
        };
        SetScrollInfo(window.hwnd, SB_VERT, &scroll, 1);
        for child in &window.children {
            let [x, y, w, h] = child.area;
            let [x, y, w, h] = [x, y - window.scroll, w, h].map(|n| window.fonts.px(n));
            SetWindowPos(
                child.hwnd,
                null_mut(),
                x,
                y,
                w,
                h,
                SWP_NOACTIVATE | SWP_NOZORDER,
            );
            if matches!(child.handler, Handler::Files) {
                // WM_SETTEXT may request a synchronous paint during layout. Draw
                // again once the model borrow is released, including on resize.
                InvalidateRect(child.hwnd, null(), 0);
            }
        }
    }
}

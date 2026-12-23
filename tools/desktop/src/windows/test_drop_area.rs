//! Exercise the native paint path without capturing the desktop or opening a file picker.
use super::*;
use image::{Rgb, RgbImage};

fn rgb(color: COLORREF) -> Rgb<u8> {
    let [r, g, b, _] = color.to_le_bytes();
    Rgb([r, g, b])
}

fn capture() -> RgbImage {
    let (area, choose) = WINDOW.with_borrow(|slot| {
        let controls = &slot.as_ref().unwrap().children;
        let area = controls
            .iter()
            .find(|c| matches!(c.handler, Handler::Files))
            .unwrap();
        let choose = controls
            .iter()
            .find(|c| matches!(&c.handler, Handler::Button(b) if b.action == Action::Input))
            .unwrap();
        (area.hwnd, choose.hwnd)
    });
    // Use only the file control's client pixels. WM_PRINTCLIENT makes the
    // native STATIC send WM_DRAWITEM back to the actual parent window.
    unsafe {
        let mut rect = RECT::default();
        let mut button = RECT::default();
        assert_ne!(GetWindowRect(area, &mut rect), 0);
        assert_ne!(GetWindowRect(choose, &mut button), 0);
        assert!(rect.right < button.left);
        let (width, height) = (rect.right - rect.left, rect.bottom - rect.top);
        assert!(width > 200 && height >= 80);
        let screen = GetDC(area);
        let dc = CreateCompatibleDC(screen);
        let bitmap = CreateCompatibleBitmap(screen, width, height);
        ReleaseDC(area, screen);
        assert!(!dc.is_null() && !bitmap.is_null());
        let old = SelectObject(dc, bitmap);
        SendMessageW(area, WM_PRINTCLIENT, dc as usize, PRF_CLIENT as isize);
        let pixels = RgbImage::from_fn(width as u32, height as u32, |x, y| {
            rgb(GetPixel(dc, x as i32, y as i32))
        });
        SelectObject(dc, old);
        DeleteObject(bitmap);
        DeleteDC(dc);
        pixels
    }
}

fn check_frame(empty: bool, sample: &str) {
    let image = capture();
    if let Some(dir) = std::env::var_os("Z7II_UI_SAMPLES") {
        fs::create_dir_all(&dir).unwrap();
        image
            .save(PathBuf::from(dir).join(format!("{sample}.bmp")))
            .unwrap();
    }
    let accent = rgb(unsafe { GetSysColor(COLOR_HOTLIGHT) });
    let (w, h) = image.dimensions();
    // Check both horizontal and vertical edges, excluding rounded corners.
    for (length, depth, horizontal) in [(w, h, true), (h, w, false)] {
        for far in [false, true] {
            let range = length / 5..length * 4 / 5;
            let painted = range
                .clone()
                .filter(|&n| {
                    (0..h / 10).any(|i| {
                        let d = if far { depth - 1 - i } else { i };
                        let (x, y) = if horizontal { (n, d) } else { (d, n) };
                        *image.get_pixel(x, y) == accent
                    })
                })
                .count();
            let percent = 100 * painted / range.len();
            let expected = if empty { 30..=85 } else { 95..=100 };
            assert!(
                expected.contains(&percent),
                "{sample}: {percent}% edge coverage (horizontal={horizontal}, far={far})"
            );
        }
    }
}

pub(super) fn check(hwnd: HWND) {
    let resize = |scale| unsafe {
        SetWindowPos(
            hwnd,
            null_mut(),
            0,
            0,
            825 * scale,
            560 * scale,
            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE,
        );
    };
    WINDOW.with_borrow_mut(|slot| {
        slot.as_mut()
            .unwrap()
            .dispatch(Event::new(Action::Language, 1));
    });
    check_frame(true, "empty");
    WINDOW.with_borrow_mut(|slot| {
        let mut input = Event::new(Action::Input, "");
        input.paths.push(PathBuf::from(r"..\macos\Identity.cube"));
        slot.as_mut().unwrap().dispatch(input);
    });
    check_frame(false, "selected");
    resize(1);
    WINDOW.with_borrow_mut(|slot| {
        let window = slot.as_mut().unwrap();
        window.dispatch(Event::new(Action::Clear, ""));
        window.dispatch(Event::new(Action::Language, 0));
    });
    check_frame(true, "cleared");
    // Exercise a multi-pixel dash even on 100% CI displays.
    let original = WINDOW.with_borrow_mut(|slot| {
        let window = slot.as_mut().unwrap();
        std::mem::replace(&mut window.fonts, Fonts::new(192))
    });
    resize(2);
    check_frame(true, "scaled");
    WINDOW.with_borrow_mut(|slot| {
        let window = slot.as_mut().unwrap();
        let scaled = std::mem::replace(&mut window.fonts, original);
        window.render();
        drop(scaled);
    });
}

use super::{
    app::{Action, App, Event, Language, TOOLS},
    card,
    ui::{Row, View},
};
use std::{
    fs,
    path::{Path, PathBuf},
    time::{Duration, Instant},
};

fn select(app: &mut App, action: Action, paths: &[&Path]) {
    app.dispatch(Event {
        action,
        paths: paths.iter().map(PathBuf::from).collect(),
        value: String::new(),
    });
}

fn settle(app: &mut App) {
    let start = Instant::now();
    while app.sessions.iter().any(|s| s.job.is_some()) {
        assert!(start.elapsed() < Duration::from_secs(60));
        app.poll();
        std::thread::sleep(Duration::from_millis(5));
    }
}

fn enabled(view: &View, action: Action) -> bool {
    view.buttons.iter().any(|b| b.action == action && b.enabled)
}

#[cfg(target_os = "macos")]
fn check_adapter(view: &View) {
    use std::ffi::{CString, c_char};
    unsafe extern "C" {
        fn z7_validate_screen(json: *const c_char) -> bool;
    }
    let json = CString::new(serde_json::to_vec(view).unwrap()).unwrap();
    assert!(unsafe { z7_validate_screen(json.as_ptr()) });
}

#[test]
fn every_tab_renders_in_both_languages() {
    let mut app = App::new(Language::English);
    for chinese in [0, 1] {
        app.dispatch(Event::new(Action::Language, chinese));
        for i in 0..TOOLS.len() {
            app.dispatch(Event::new(Action::Tab, i));
            let view = app.view();
            assert_eq!(view.selected, i);
            assert_eq!(view.tabs.len(), TOOLS.len());
            assert_eq!(view.heading.is_ascii(), chinese == 0);
            assert!(!enabled(&view, Action::Run));
            assert!(view.rows.iter().any(|r| matches!(r, Row::Files { .. })));
            #[cfg(target_os = "macos")]
            check_adapter(&view);
        }
    }
}

#[test]
fn editing_and_background_work_stay_in_their_own_tab() {
    let dir = tempfile::tempdir().unwrap();
    let sample = dir.path().join("测试.cube");
    fs::write(&sample, include_bytes!("../../macos/Identity.cube")).unwrap();
    let mut app = App::new(Language::English);
    app.dispatch(Event::new(Action::Tab, 1));
    select(&mut app, Action::Input, &[&sample]);
    assert_eq!(app.sessions[1].form.name, "COLOR");
    select(&mut app, Action::Folder, &[dir.path()]);
    for name in [
        "",
        "a/b",
        "..\\x",
        "X:out",
        "Bad.name",
        "12345678901234567890",
    ] {
        app.dispatch(Event::new(Action::Name, name));
        assert!(!enabled(&app.view(), Action::Run));
    }
    app.dispatch(Event::new(Action::Name, "Sample 01"));
    assert!(enabled(&app.view(), Action::Run));
    app.dispatch(Event::new(Action::Run, ""));
    app.dispatch(Event::new(Action::Clear, ""));
    app.dispatch(Event::new(Action::Tab, 2));
    assert!(app.view().tabs[1].busy);
    assert!(app.sessions[2].form.files.is_empty());
    settle(&mut app);
    assert!(app.view().log.is_empty());
    app.dispatch(Event::new(Action::Tab, 1));
    assert!(!app.view().failed, "{}", app.view().log);
    assert_eq!(app.sessions[1].form.name, "Sample 01");
    assert!(enabled(&app.view(), Action::Open));
    assert!(dir.path().join("Sample 01.LUT").exists());
    assert!(dir.path().join("Sample 01.Y3D").exists());
    app.dispatch(Event::new(Action::Run, ""));
    settle(&mut app);
    assert!(app.view().failed);
}

#[test]
fn merge_reference_and_input_limits() {
    let dir = tempfile::tempdir().unwrap();
    let frames: Vec<_> = (1..=33)
        .map(|i| {
            let p = dir.path().join(format!("frame{i}.NEF"));
            fs::write(&p, []).unwrap();
            p
        })
        .collect();
    let mut app = App::new(Language::English);
    app.dispatch(Event::new(Action::Tab, 2));
    select(
        &mut app,
        Action::Input,
        &[&frames[9], &frames[1], &frames[9]],
    );
    assert_eq!(app.sessions[2].form.name, "frame2");
    assert!(enabled(&app.view(), Action::Calculate));
    assert!(!enabled(&app.view(), Action::Run));
    app.dispatch(Event::new(Action::Reference, 1));
    select(&mut app, Action::Input, &[&frames[0], &frames[2]]);
    select(&mut app, Action::Folder, &[dir.path()]);
    assert_eq!(app.sessions[2].form.files[0], frames[9]);
    assert!(enabled(&app.view(), Action::Run));
    #[cfg(target_os = "macos")]
    check_adapter(&app.view());
    app.dispatch(Event {
        action: Action::Input,
        value: String::new(),
        paths: frames,
    });
    assert!(app.view().failed);
    assert_eq!(app.sessions[2].form.files.len(), 4);
    select(&mut app, Action::Input, &[dir.path()]);
    assert!(app.view().failed);
    app.dispatch(Event::new(Action::Tab, 4));
    select(&mut app, Action::Input, &[dir.path()]);
    assert!(enabled(&app.view(), Action::Run));
}

#[test]
fn pixel_shift_keeps_capture_order_and_filters_options() {
    let dir = tempfile::tempdir().unwrap();
    let mut app = App::new(Language::English);
    app.dispatch(Event::new(Action::Tab, 5));
    for file in ["DSC_10.NEF", "DSC_2.nef", "._DSC_2.nef", "DSC_2.JPG"] {
        fs::write(dir.path().join(file), []).unwrap();
    }
    select(&mut app, Action::Input, &[dir.path()]);
    select(&mut app, Action::Folder, &[dir.path()]);
    app.dispatch(Event::new(Action::Reference, 1));
    app.dispatch(Event::new(Action::Scale, 2));
    app.dispatch(Event::new(Action::LocalMotion, 1));
    let f = &app.sessions[5].form;
    assert_eq!(f.files.len(), 2);
    assert!(f.files[0].ends_with("DSC_2.nef"));
    assert_eq!(f.name, "DSC_2");
    assert!(enabled(&app.view(), Action::Run));
    assert!(!enabled(&app.view(), Action::Calculate));
    let args = |app: &App| {
        let mut cmd = std::process::Command::new("Z7IITools");
        app.sessions[5].form.pixel.configure(&mut cmd);
        cmd.get_args()
            .map(|a| a.to_str().unwrap())
            .collect::<Vec<_>>()
            .join(" ")
    };
    assert_eq!(
        args(&app),
        "pixelshift merge --algorithm adaptive --scale 2 --reference 1 --local-motion"
    );
    app.dispatch(Event::new(Action::Algorithm, 3));
    assert_eq!(args(&app), "pixelshift merge --algorithm legacy");
    assert!(!enabled(&app.view(), Action::Run));
    app.dispatch(Event::new(Action::Algorithm, 2));
    app.dispatch(Event::new(Action::Compensation, 2));
    assert_eq!(
        args(&app),
        "pixelshift merge --algorithm handheld --scale 2 --reference 1 --motion-compensation off"
    );
    let original = dir.path().join("DSC_2.DNG");
    fs::write(&original, b"keep").unwrap();
    app.dispatch(Event::new(Action::Run, ""));
    assert!(enabled(&app.view(), Action::Cancel));
    settle(&mut app);
    assert!(app.view().failed);
    assert_eq!(fs::read(original).unwrap(), b"keep");
    app.dispatch(Event::new(Action::Clear, ""));
    assert_eq!(app.sessions[5].form.pixel.reference, 0);
}

#[test]
fn invalid_input_never_unlocks_copy_or_export() {
    let dir = tempfile::tempdir().unwrap();
    let file = dir.path().join(card::HOST);
    fs::write(&file, b"wrong model").unwrap();
    let out = dir.path().join("out");
    fs::create_dir(&out).unwrap();
    let mut app = App::new(Language::English);
    select(&mut app, Action::Input, &[&file]);
    select(&mut app, Action::Folder, &[&out]);
    app.dispatch(Event::new(Action::Run, ""));
    settle(&mut app);
    assert!(app.view().failed);
    assert!(!enabled(&app.view(), Action::Copy));
    select(&mut app, Action::Copy, &[&out]);
    assert!(app.review.is_none());
    assert_eq!(fs::read_dir(&out).unwrap().count(), 0);

    app.dispatch(Event::new(Action::Tab, 3));
    for name in [
        "Clip.MOV",
        "Clip.Z0",
        "Clip.ZXY",
        "Clip.ZRV.txt",
        "Clip.Z00",
        "Clip.z103",
        "Clip.ZRV",
    ] {
        let video = dir.path().join(name);
        fs::write(&video, []).unwrap();
        select(&mut app, Action::Input, &[&video]);
        let accepted = matches!(name, "Clip.Z00" | "Clip.z103" | "Clip.ZRV");
        assert_eq!(app.view().tabs[3].busy, accepted, "{name}");
        settle(&mut app);
        assert!(app.view().failed);
        assert!(!enabled(&app.view(), Action::Run));
    }
}

#[test]
fn card_review_blocks_other_actions_until_cancelled() {
    let dir = tempfile::tempdir().unwrap();
    let mut app = App::new(Language::English);
    app.dispatch(Event::new(Action::Step, 1));
    // Exercise the review state without selecting a physical drive.
    let mut plan = card::Plan::prepare(&app.sessions[0].form, dir.path(), false, app.lang).unwrap();
    plan.card = true;
    plan.previous = vec!["Z72APP.BIN".into(), "Z72SLV.BIN".into()];
    app.review = Some(plan);
    app.dispatch(Event::new(Action::Tab, 1));
    app.dispatch(Event::new(Action::Language, 1));
    let view = app.view();
    assert_eq!(view.selected, 0);
    let review = view.review.as_ref().unwrap();
    assert!(review.title.contains(card::version()));
    assert!(review.message.contains(dir.path().to_str().unwrap()));
    assert!(review.message.contains("backup"));
    assert!(
        review
            .message
            .contains("Z72MAIN.BIN, Z72SMAIN.BIN, Z72SLV.BIN, Z72APP.BIN")
    );
    assert!(review.message.contains("1.70-r5"));
    assert_eq!(review.cancel, "Cancel");
    #[cfg(target_os = "macos")]
    check_adapter(&view);
    app.dispatch(Event::new(Action::Confirm, 0));
    assert!(app.view().review.is_none());
    assert!(app.sessions[0].job.is_none());
    assert_eq!(fs::read_dir(dir.path()).unwrap().count(), 0);
    app.dispatch(Event::new(Action::Tab, 1));
    assert_eq!(app.view().selected, 1);
}

#[test]
fn module_export_checks_release_and_preserves_existing_files() {
    let dir = tempfile::tempdir().unwrap();
    let mut app = App::new(Language::English);
    app.dispatch(Event::new(Action::Step, 1));
    assert!(enabled(&app.view(), Action::Save));
    #[cfg(target_os = "macos")]
    check_adapter(&app.view());
    select(&mut app, Action::Copy, &[dir.path()]);
    assert!(app.view().failed && app.review.is_none());
    let calibration = dir.path().join("Z72NPCAL.BIN");
    fs::write(&calibration, b"keep").unwrap();
    select(&mut app, Action::Save, &[dir.path()]);
    settle(&mut app);
    assert!(!app.view().failed, "{}", app.view().log);
    for file in ["Z72MAIN.BIN", "Z72SMAIN.BIN", "Z72SLV.BIN", "Z72APP.BIN"] {
        let original = Path::new(env!("CARGO_MANIFEST_DIR"))
            .join("../../releases/latest")
            .join(file);
        assert_eq!(
            fs::read(original).unwrap(),
            fs::read(dir.path().join(file)).unwrap()
        );
    }
    assert_eq!(fs::read(calibration).unwrap(), b"keep");
    select(&mut app, Action::Save, &[dir.path()]);
    assert!(app.view().failed);
    let next = tempfile::tempdir().unwrap();
    app.dispatch(Event::new(Action::Calibration, 1));
    select(&mut app, Action::Save, &[next.path()]);
    settle(&mut app);
    assert!(next.path().join("Z72NPCAL.BIN").is_file());
}

#[test]
fn video_inspection_validation_reports_and_cancel() {
    // A ZRV12 header and timeout records exercise the exporter without a camera fixture.
    let root = tempfile::tempdir().unwrap();
    let source = root.path().join("test.ZRV");
    let mut bytes = vec![0; 65 * 4096];
    fn block(output: &mut [u8], tag: &[u8; 4], words: &[u32]) {
        output[..4].copy_from_slice(tag);
        let (fields, _) = output[4..].as_chunks_mut::<4>();
        for (field, value) in fields.iter_mut().zip(words) {
            *field = value.to_le_bytes();
        }
    }
    block(
        &mut bytes,
        b"ZRS1",
        &[
            12, 0x01700072, 64, 2070, 1166, 3120, 12, 25, 1, 0x02010100, 2070, 1166,
        ],
    );
    for i in 1..=64 {
        block(
            &mut bytes[i * 4096..],
            b"ZFR1",
            &[64, 0, i as u32, 0x54900000, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 3],
        );
    }
    fs::write(&source, bytes).unwrap();
    let mut app = App::new(Language::English);
    app.dispatch(Event::new(Action::Tab, 3));
    select(&mut app, Action::Input, &[&source]);
    settle(&mut app);
    assert!(!app.view().failed, "{}", app.view().log);
    select(&mut app, Action::Folder, &[root.path()]);
    assert!(enabled(&app.view(), Action::Report));
    app.dispatch(Event::new(Action::Black, "4095"));
    assert!(!enabled(&app.view(), Action::Run));
    app.dispatch(Event::new(Action::Black, "256"));
    assert!(enabled(&app.view(), Action::Run));
    #[cfg(target_os = "macos")]
    check_adapter(&app.view());
    app.dispatch(Event::new(Action::Details, ""));
    settle(&mut app);
    assert!(
        root.path().join("test_frame_details.csv").exists(),
        "{}",
        app.view().log
    );
    app.dispatch(Event::new(Action::Run, ""));
    assert!(enabled(&app.view(), Action::Cancel));
    app.dispatch(Event::new(Action::Cancel, ""));
    settle(&mut app);
    assert_eq!(app.view().status, "Export cancelled");
    assert_eq!(fs::read_dir(root.path()).unwrap().count(), 2);
}

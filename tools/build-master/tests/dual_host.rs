use build_master::firmware;
use std::{env, fs, path::PathBuf};

#[test]
#[ignore = "Requires Z7II_STOCK_FIRMWARE fixture"]
fn builds_the_r5_dual_e6_update() {
    let input = PathBuf::from(env::var_os("Z7II_STOCK_FIRMWARE").expect("Set Z7II_STOCK_FIRMWARE"));
    let temp = tempfile::tempdir().unwrap();
    let output = temp.path().join("Z7_2_0170.bin");
    let report = firmware::build(&input, &output, |_| {}).unwrap();
    assert_eq!(
        report.sha256,
        "5620bc096b66f702106156711cbd0994bc876408081727b5dab1f1e0d8c9d91e"
    );
    let manifest: serde_json::Value =
        serde_json::from_slice(&fs::read(report.manifest).unwrap()).unwrap();
    assert_eq!(manifest["host_version"], "1.70-r5");
    assert_eq!(manifest["roundtrip_verified"], true);
    assert_eq!(manifest["camera_verified"], false);
    assert_eq!(
        manifest["changed_members"],
        serde_json::json!(["eg1840_mas_01700", "eg1840_sla_01700"])
    );
}

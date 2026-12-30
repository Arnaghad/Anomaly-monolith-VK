fn main() {
    println!("cargo:rerun-if-changed=launcher.rc");
    println!("cargo:rerun-if-changed=../src/launcher/anomaly_launcher.ico");
    if std::env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("windows") {
        embed_resource::compile("launcher.rc", embed_resource::NONE)
            .manifest_required()
            .expect("Could not embed the Anomaly icon");
    }
}

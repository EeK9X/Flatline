include!("../appkit/build/resources.rs");

fn main() {
    println!("cargo:rerun-if-changed=../appkit/build/resources.rs");
    // Windows' event tracing, which measures frames, needs administrator rights.
    let version = env!("CARGO_PKG_VERSION");
    let about = "Flatline (Rust preview): frame times and frame caps";
    add_admin_resources("Flatline-Rust", about, version, "../../src/app/spikebuster.ico", "bins");
}

include!("../appkit/build/resources.rs");

fn main() {
    println!("cargo:rerun-if-changed=../appkit/build/resources.rs");
    let version = env!("CARGO_PKG_VERSION");
    add_resources("My-App-Rust", "My App (Rust preview): what it does", version, "../../src/app.ico", "bins");
}

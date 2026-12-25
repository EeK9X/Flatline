include!("build/resources.rs");

fn main() {
    println!("cargo:rerun-if-changed=build/resources.rs");
    add_resources("appkit-example", "appkit example", env!("CARGO_PKG_VERSION"), "build/example.ico", "examples");
}

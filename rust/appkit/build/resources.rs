// Shared by every app's build.rs with `include!`. Puts the icon, the version and the manifest in the exe, with
// Microsoft's resource format and the MinGW tool that is already needed for linking.

/// `name`: file name without ".exe" and what Windows shows as product. `bins`: the link argument Cargo should use.
#[allow(dead_code)]
fn add_resources(name: &str, about: &str, version: &str, icon: &str, bins: &str) {
    resources(name, about, version, icon, bins, "asInvoker");
}

/// For an app that can't work without admin rights: Windows asks for them at every start.
#[allow(dead_code)]
fn add_admin_resources(name: &str, about: &str, version: &str, icon: &str, bins: &str) {
    resources(name, about, version, icon, bins, "requireAdministrator");
}

fn resources(name: &str, about: &str, version: &str, icon: &str, bins: &str, level: &str) {
    use std::{env, fs, path::PathBuf, process::Command};

    let out = PathBuf::from(env::var("OUT_DIR").unwrap());
    let mut n: Vec<u32> = version
        .split(|c: char| !c.is_ascii_digit())
        .filter(|s| !s.is_empty())
        .map(|s| s.parse().unwrap())
        .collect();
    n.resize(4, 0);
    let numbers = format!("{},{},{},{}", n[0], n[1], n[2], n[3]);
    let icon = fs::canonicalize(icon).unwrap();
    // PerMonitorV2: sharp on every screen. Common controls 6: the edit box.
    let manifest = format!(
        r#"<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
  <assemblyIdentity type="win32" name="EeK9X.{name}" version="{}" processorArchitecture="amd64"/>
  <dependency><dependentAssembly><assemblyIdentity type="win32" name="Microsoft.Windows.Common-Controls" version="6.0.0.0" processorArchitecture="amd64" publicKeyToken="6595b64144ccf1df" language="*"/></dependentAssembly></dependency>
  <trustInfo xmlns="urn:schemas-microsoft-com:asm.v3"><security><requestedPrivileges><requestedExecutionLevel level="{level}" uiAccess="false"/></requestedPrivileges></security></trustInfo>
  <compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1"><application><supportedOS Id="{{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}}"/></application></compatibility>
  <application xmlns="urn:schemas-microsoft-com:asm.v3"><windowsSettings>
    <dpiAwareness xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">PerMonitorV2</dpiAwareness>
    <dpiAware xmlns="http://schemas.microsoft.com/SMI/2005/WindowsSettings">true/pm</dpiAware>
    <longPathAware xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">true</longPathAware>
    <activeCodePage xmlns="http://schemas.microsoft.com/SMI/2019/WindowsSettings">UTF-8</activeCodePage>
  </windowsSettings></application>
</assembly>
"#,
        numbers.replace(',', ".")
    );
    fs::write(out.join("app.manifest"), manifest).unwrap();
    let rc = format!(
        r#"1 ICON "{}"
1 24 "app.manifest"
1 VERSIONINFO
FILEVERSION {numbers}
PRODUCTVERSION {numbers}
BEGIN
  BLOCK "StringFileInfo"
  BEGIN
    BLOCK "040904b0"
    BEGIN
      VALUE "CompanyName", "EeK9X"
      VALUE "FileDescription", "{about}"
      VALUE "FileVersion", "{version}"
      VALUE "InternalName", "{name}"
      VALUE "OriginalFilename", "{name}.exe"
      VALUE "ProductName", "{name}"
      VALUE "ProductVersion", "{version}"
    END
  END
  BLOCK "VarFileInfo"
  BEGIN
    VALUE "Translation", 0x409, 1200
  END
END
"#,
        icon.display()
    );
    fs::write(out.join("app.rc"), rc).unwrap();
    let ok = Command::new("x86_64-w64-mingw32-windres")
        .current_dir(&out)
        .args(["--codepage=65001", "app.rc", "-O", "coff", "-o", "app.res"])
        .status()
        .expect("x86_64-w64-mingw32-windres (package gcc-mingw-w64-x86-64) is needed to build");
    assert!(ok.success(), "windres failed");
    println!("cargo:rustc-link-arg-{bins}={}", out.join("app.res").display());
    println!("cargo:rerun-if-changed={}", icon.display());
    println!("cargo:rerun-if-changed=build.rs");
}

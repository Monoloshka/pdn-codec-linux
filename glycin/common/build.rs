// Общий build.rs обоих загрузчиков: собирает тот же декодер src/pdn.c,
// что и модуль gdk-pixbuf и плагин Qt.
use std::path::PathBuf;

fn main() {
    let root = PathBuf::from(std::env::var("CARGO_MANIFEST_DIR").unwrap()).join("../..");
    let src = root.join("src");
    let localedir = std::env::var("PDN_LOCALEDIR").unwrap_or_else(|_| "/usr/share/locale".into());
    let mut b = cc::Build::new();
    b.file(src.join("pdn.c"))
        .include(&src)
        .define("_DEFAULT_SOURCE", None)
        .define("GETTEXT_PACKAGE", "\"pdn-codec\"")
        .define("PDN_LOCALEDIR", format!("\"{localedir}\"").as_str())
        .flag_if_supported("-std=gnu99")
        .warnings(true);
    if std::env::var_os("PDN_DISABLE_NLS").is_some() {
        b.define("PDN_DISABLE_NLS", None);
    }
    b.compile("pdn");
    println!("cargo:rustc-link-lib=z");
    for f in ["pdn.c", "pdn.h", "pdn-i18n.h"] {
        println!("cargo:rerun-if-changed={}", src.join(f).display());
    }
    println!("cargo:rerun-if-env-changed=PDN_LOCALEDIR");
    println!("cargo:rerun-if-env-changed=PDN_DISABLE_NLS");
}

// Generates boring-sys's bindings.rs for a cross target, with the options of
// boring-sys/build/main.rs (signal-v5.4.0) generate_bindings().
// Usage: boring-bindgen <include dir> <sysroot> <clang target> <out file>
use std::env;
use std::fs;
use std::path::Path;

fn main() {
    let args: Vec<String> = env::args().collect();
    let (include, sysroot, target, out) = (&args[1], &args[2], &args[3], &args[4]);
    let mut builder = bindgen::Builder::default()
        .rust_target(bindgen::RustTarget::stable(77, 0).unwrap())
        .derive_copy(true)
        .derive_debug(true)
        .derive_default(true)
        .derive_eq(false)
        .derive_partialeq(false)
        .default_enum_style(bindgen::EnumVariation::NewType { is_bitfield: false, is_global: false })
        .default_macro_constant_type(bindgen::MacroTypeVariation::Signed)
        .generate_comments(true)
        .fit_macro_constants(false)
        .size_t_is_usize(true)
        .layout_tests(false)
        .merge_extern_blocks(true)
        .prepend_enum_name(true)
        .allowlist_file(r".*[/\\]include[/\\]openssl[/\\].*")
        .opaque_type("FILE")
        .clang_arg(format!("--target={target}"))
        .clang_arg("-I")
        .clang_arg(include)
        .clang_arg("--sysroot")
        .clang_arg(sysroot)
        .formatter(bindgen::Formatter::Prettyplease);
    let must_have = ["aes.h", "asn1_mac.h", "asn1t.h", "blake2.h", "blowfish.h", "cast.h", "chacha.h",
        "cmac.h", "cpu.h", "curve25519.h", "des.h", "dtls1.h", "err.h", "hkdf.h", "hpke.h", "ossl_typ.h",
        "pkcs12.h", "poly1305.h", "x509v3.h"];
    let others = ["hmac.h", "hrss.h", "md4.h", "md5.h", "mldsa.h", "mlkem.h", "obj_mac.h", "objects.h",
        "opensslv.h", "rand.h", "rc4.h", "ripemd.h", "siphash.h", "srtp.h", "trust_token.h"];
    for header in must_have.iter().chain(others.iter()) {
        let path = Path::new(include).join("openssl").join(header);
        if path.exists() {
            builder = builder.header(path.to_str().unwrap());
        } else if must_have.contains(header) {
            panic!("missing {header}");
        }
    }
    let mut code = Vec::new();
    builder.generate().expect("bindings").write(Box::new(&mut code)).unwrap();
    // As ensure_err_lib_enum_is_named()
    let src = String::from_utf8_lossy(&code).into_owned();
    let enum_type = src.split_once("ERR_LIB_SSL:").and_then(|(_, d)| Some(d.split_once('=')?.0.to_owned()))
        .unwrap_or_else(|| "_bindgen_ty_1".to_owned());
    code.extend_from_slice(format!("\n/// Newtype for [`ERR_LIB_SSL`] constants\npub use {enum_type} as ErrLib;\n").as_bytes());
    fs::write(out, code).unwrap();
}

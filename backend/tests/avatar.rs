use signal_backend::avatar::avatar_token;

// The token names the picture to Telepathy and contactsd, which cache by it:
// the same picture keeps its token, a new one gets another.
#[test]
fn the_same_picture_keeps_its_token() {
    assert_eq!(avatar_token(b"jpeg one"), avatar_token(b"jpeg one"));
    assert_ne!(avatar_token(b"jpeg one"), avatar_token(b"jpeg two"));
}

#[test]
fn the_token_is_the_pictures_sha256_in_hex() {
    assert_eq!(
        avatar_token(b"abc"),
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
    );
}

use signal_backend::device::link_url;

// Signal Desktop's QR code: the address to send the account to, and the key
// to encrypt it with.
const LINK: &str = "sgnl://linkdevice?uuid=YWJjZGVmZ2hpamtsbW5vcA&pub_key=BQ%2Bkey";

#[test]
fn a_device_link_is_read_from_its_qr_code() {
    let url = link_url(LINK).unwrap();
    assert_eq!(url.as_str(), LINK);
}

#[test]
fn the_link_is_read_without_surrounding_space() {
    assert!(link_url(&format!(" {LINK}\n")).is_some());
}

// Anything else the camera reads is no device to link.
#[test]
fn other_codes_are_no_device_links() {
    for text in [
        "https://signal.org/linkdevice?uuid=a&pub_key=b",
        "sgnl://signal.me/#p/+447700900123",
        "sgnl://linkdevice?uuid=a",
        "sgnl://linkdevice?pub_key=b",
        "sgnl://linkdevice?uuid=&pub_key=b",
        "not a link",
    ] {
        assert!(link_url(text).is_none(), "{text}");
    }
}

use signal_backend::discovery::e164;

// Ofcom's range for drama: numbers that belong to no one.
const OWN: &str = "+447700900456";

#[test]
fn a_local_number_takes_the_country_of_our_own_number() {
    assert_eq!(e164("07700 900123", OWN), Some("+447700900123".to_string()));
}

#[test]
fn an_international_number_keeps_its_country() {
    assert_eq!(
        e164("+1 202 555 0143", OWN),
        Some("+12025550143".to_string())
    );
    assert_eq!(
        e164("001 202 555 0143", OWN),
        Some("+12025550143".to_string())
    );
}

#[test]
fn text_that_is_no_number_is_left_out() {
    assert_eq!(e164("call me", OWN), None);
}

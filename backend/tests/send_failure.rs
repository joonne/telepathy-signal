use presage::libsignal_service::prelude::{ServiceError, Uuid};
use presage::libsignal_service::protocol::{Aci, ServiceId};
use presage::libsignal_service::sender::MessageSenderError;
use signal_backend::outgoing::{SendFailure, send_failure};

type Error = presage::Error<std::io::Error>;

fn timeout() -> ServiceError {
    ServiceError::Timeout { reason: "test" }
}

#[test]
fn a_network_timeout_is_temporary() {
    assert_eq!(
        send_failure(&Error::ServiceError(timeout())),
        SendFailure::Temporary
    );
    assert_eq!(
        send_failure(&Error::from(MessageSenderError::ServiceError(timeout()))),
        SendFailure::Temporary
    );
}

#[test]
fn losing_the_connection_is_temporary() {
    for error in [
        ServiceError::IO(std::io::Error::from(std::io::ErrorKind::ConnectionReset)),
        ServiceError::WsClosing { reason: "test" },
        ServiceError::SendError {
            reason: "test".to_owned(),
        },
        ServiceError::RateLimitExceeded { retry_after: None },
    ] {
        assert_eq!(
            send_failure(&Error::ServiceError(error)),
            SendFailure::Temporary
        );
    }
}

#[test]
fn a_server_error_is_temporary() {
    let error = ServiceError::UnhandledResponseCode {
        status: http::StatusCode::SERVICE_UNAVAILABLE,
        body: String::new(),
    };

    assert_eq!(
        send_failure(&Error::ServiceError(error)),
        SendFailure::Temporary
    );
}

#[test]
fn a_client_error_is_permanent() {
    let error = ServiceError::UnhandledResponseCode {
        status: http::StatusCode::GONE,
        body: String::new(),
    };

    assert_eq!(
        send_failure(&Error::ServiceError(error)),
        SendFailure::Permanent
    );
}

#[test]
fn a_dropped_message_pipe_or_timeout_is_temporary() {
    assert_eq!(
        send_failure(&Error::MessagePipeNotStarted),
        SendFailure::Temporary
    );
    assert_eq!(
        send_failure(&Error::MessagePipeInterruptedError),
        SendFailure::Temporary
    );
    assert_eq!(
        send_failure(&Error::IoError(std::io::Error::from(
            std::io::ErrorKind::TimedOut
        ))),
        SendFailure::Temporary
    );
}

#[test]
fn a_peer_that_cannot_be_reached_is_permanent() {
    let peer = ServiceId::Aci(Aci::from(Uuid::nil()));
    for error in [
        MessageSenderError::NotFound { service_id: peer },
        MessageSenderError::UntrustedIdentity { address: peer },
        MessageSenderError::ServiceError(ServiceError::Unauthorized),
    ] {
        assert_eq!(send_failure(&Error::from(error)), SendFailure::Permanent);
    }
}

#[test]
fn a_store_error_is_permanent() {
    assert_eq!(
        send_failure(&Error::Store(std::io::Error::from(
            std::io::ErrorKind::TimedOut
        ))),
        SendFailure::Permanent
    );
}

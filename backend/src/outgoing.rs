use presage::libsignal_service::content::DataMessage;
use presage::libsignal_service::prelude::{ServiceError, Uuid};
use presage::libsignal_service::protocol::{Aci, ServiceId};
use presage::libsignal_service::sender::MessageSenderError;

/// Why a message was not sent; the values of SIGNAL_SEND_* in signal_backend.h.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[repr(i32)]
pub enum SendFailure {
    Temporary = 0,
    Permanent = 1,
}

/// The text message to send, with our profile key. Signal clients send the
/// key with every message: it lets the peer read our profile and add us to
/// groups. The chat's disappearing timer is left out: Presage fills it in
/// with its version, where a timer set here would announce a change.
pub fn outgoing(text: &str, sent_at: u64, profile_key: [u8; 32]) -> DataMessage {
    DataMessage {
        body: Some(text.to_owned()),
        timestamp: Some(sent_at),
        profile_key: Some(profile_key.to_vec()),
        ..Default::default()
    }
}

/// The peer to send to, from its ACI.
pub fn recipient(aci: &str) -> Result<ServiceId, SendFailure> {
    Uuid::parse_str(aci)
        .map(|uuid| ServiceId::Aci(Aci::from(uuid)))
        .map_err(|_| SendFailure::Permanent)
}

/// Whether a failed send is worth retrying.
pub fn send_failure<S: std::error::Error>(error: &presage::Error<S>) -> SendFailure {
    match error {
        presage::Error::ServiceError(error) => service_failure(error),
        presage::Error::IoError(_)
        | presage::Error::Timeout(_)
        | presage::Error::MessagePipeNotStarted
        | presage::Error::MessagePipeInterruptedError => SendFailure::Temporary,
        presage::Error::MessageSenderError(error) => match error.as_ref() {
            MessageSenderError::ServiceError(error) => service_failure(error),
            _ => SendFailure::Permanent,
        },
        _ => SendFailure::Permanent,
    }
}

fn service_failure(error: &ServiceError) -> SendFailure {
    match error {
        ServiceError::Timeout { .. }
        | ServiceError::IO(_)
        | ServiceError::WsError(_)
        | ServiceError::WsClosing { .. }
        | ServiceError::SendError { .. }
        | ServiceError::RateLimitExceeded { .. } => SendFailure::Temporary,
        ServiceError::UnhandledResponseCode { status, .. } if status.is_server_error() => {
            SendFailure::Temporary
        }
        _ => SendFailure::Permanent,
    }
}

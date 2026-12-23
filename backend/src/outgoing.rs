use presage::libsignal_service::content::{DataMessage, EditMessage};
use presage::libsignal_service::prelude::ServiceError;
use presage::libsignal_service::protocol::ServiceId;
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

/// Our edit of our message sent at `target_sent_at`: the new text, as a
/// message of its own sent at `sent_at`.
pub fn edit(text: &str, sent_at: u64, target_sent_at: u64, profile_key: [u8; 32]) -> EditMessage {
    EditMessage {
        target_sent_timestamp: Some(target_sent_at),
        data_message: Some(outgoing(text, sent_at, profile_key)),
    }
}

/// The peer to send to, from its ACI, or `PNI:<uuid>` for someone found by
/// number alone.
pub fn recipient(id: &str) -> Result<ServiceId, SendFailure> {
    ServiceId::parse_from_service_id_string(id).ok_or(SendFailure::Permanent)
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

/// What kind of failure an error is, to log: the names of its variants, as
/// "ServiceError/UnhandledResponseCode". Their fields are left out, as they
/// can hold who a message was for or what the server answered.
pub fn failure_kind<S: std::error::Error>(error: &presage::Error<S>) -> String {
    format!("{error:?}")
        .chars()
        .take_while(|c| c.is_ascii_alphanumeric() || *c == '(')
        .collect::<String>()
        .split('(')
        .filter(|name| !name.is_empty())
        .collect::<Vec<_>>()
        .join("/")
}

/// What became of a typing message, to log.
pub fn typing_outcome<S: std::error::Error>(sent: &Result<(), presage::Error<S>>) -> String {
    match sent {
        Ok(()) => "typing sent".to_owned(),
        Err(error) => format!("typing not sent: {}", failure_kind(error)),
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

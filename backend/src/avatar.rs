use sha2::{Digest, Sha256};

/// The token that names a profile picture to Telepathy: its SHA-256 in hex,
/// so the same picture keeps its token.
pub fn avatar_token(picture: &[u8]) -> String {
    Sha256::digest(picture)
        .iter()
        .map(|byte| format!("{byte:02x}"))
        .collect()
}

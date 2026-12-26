//! The encrypted connection to the payload (the other side: payload/link.c).
//!
//! Noise_NNpsk0_25519_ChaChaPoly_SHA256 (noiseprotocol.org): both sides prove
//! they know the pairing code without sending it, and agree on new keys for
//! every connection. There is no unencrypted fallback: a payload that doesn't
//! speak this is refused, so nobody on the network can pass for the console.

use sha2::{Digest, Sha256};
use snow::TransportState;
use std::io::{ErrorKind, Read, Write};

const NOISE: &str = "Noise_NNpsk0_25519_ChaChaPoly_SHA256";
const PROLOGUE: &[u8] = b"ProsperoPresence link v1";
const TAG: usize = 16;
const HANDSHAKE: usize = 32 + TAG;
const MAX_PLAIN: usize = 4096;
/// The biggest answer is an icon, which the payload keeps under 4 MB.
const MAX_ANSWER: usize = 5 * 1024 * 1024;
const CODE_LEN: usize = 20;
/// No I, O, 0 or 1: they look alike on a TV.
const ALPHABET: &str = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";

/// Why there was no answer from the console.
#[derive(Debug, Clone, Copy, PartialEq)]
pub enum ConsoleError {
    /// Off, asleep, no payload, network down, or an answer that was cut off.
    Unreachable,
    /// Something is there, but it doesn't have the same pairing code.
    WrongCode,
    /// A payload from before the encrypted connection.
    OldPayload,
}

impl ConsoleError {
    /// For the window and the log.
    pub fn text(self) -> &'static str {
        match self {
            ConsoleError::Unreachable => "not reachable. Is the payload running?",
            ConsoleError::WrongCode => "pairing code missing or wrong. Type the one shown on the TV",
            ConsoleError::OldPayload => "older payload, which isn't encrypted. Send this version's to the PS5",
        }
    }
}

/// The key both sides make from the pairing code.
#[derive(Clone, PartialEq)]
pub struct PairingKey([u8; 32]);

impl PairingKey {
    /// From the code as typed: dashes, spaces and small letters are fine.
    /// None when it isn't a pairing code.
    pub fn from_code(code: &str) -> Option<PairingKey> {
        let code: String = code.chars().filter(|c| !c.is_whitespace() && *c != '-').map(|c| c.to_ascii_uppercase()).collect();
        if code.len() != CODE_LEN || !code.chars().all(|c| ALPHABET.contains(c)) {
            return None;
        }
        let mut hash = Sha256::new();
        hash.update(b"ProsperoPresence pairing v1:");
        hash.update(code.as_bytes());
        Some(PairingKey(hash.finalize().into()))
    }

    /// For when there is no code yet. The console refuses it, and shows its
    /// code on the TV if no PC has been paired.
    pub fn none() -> PairingKey {
        PairingKey([0; 32])
    }
}

/// Never the key itself, so it can't end up in a log.
impl std::fmt::Debug for PairingKey {
    fn fmt(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
        f.write_str("PairingKey")
    }
}

/// Sends one command and returns the whole answer.
pub fn ask<S: Read + Write>(stream: &mut S, key: &PairingKey, command: &str) -> Result<Vec<u8>, ConsoleError> {
    let mut noise = handshake(stream, key)?;
    send_record(stream, &mut noise, command.as_bytes())?;
    let mut answer = Vec::new();
    loop {
        let part = read_record(stream, &mut noise)?;
        if part.is_empty() {
            return Ok(answer); // the end, said by the console itself
        }
        if answer.len() + part.len() > MAX_ANSWER {
            return Err(ConsoleError::Unreachable);
        }
        answer.extend_from_slice(&part);
    }
}

fn handshake<S: Read + Write>(stream: &mut S, key: &PairingKey) -> Result<TransportState, ConsoleError> {
    use ConsoleError::*;
    let mut noise = snow::Builder::new(NOISE.parse().expect("a valid Noise name"))
        .prologue(PROLOGUE)
        .and_then(|b| b.psk(0, &key.0))
        .and_then(|b| b.build_initiator())
        .map_err(|_| Unreachable)?;
    let mut message = [0u8; HANDSHAKE];
    let n = noise.write_message(&[], &mut message).map_err(|_| Unreachable)?;
    // An older payload may have answered and hung up already: read anyway.
    let sent = stream.write_all(&message[..n]);

    let mut reply = [0u8; HANDSHAKE];
    let mut have = 0;
    while have < HANDSHAKE {
        match stream.read(&mut reply[have..]) {
            Ok(0) => break,
            Ok(n) => have += n,
            Err(e) if e.kind() == ErrorKind::Interrupted => {}
            // Hung up on: how the console turns down a wrong code.
            Err(e) if matches!(e.kind(), ErrorKind::ConnectionReset | ErrorKind::ConnectionAborted) => break,
            Err(_) => return Err(Unreachable),
        }
        if is_old_payload(&reply[..have]) {
            return Err(OldPayload);
        }
    }
    if have < HANDSHAKE {
        return Err(if have == 0 && sent.is_ok() { WrongCode } else { Unreachable });
    }
    noise.read_message(&reply, &mut []).map_err(|_| WrongCode)?;
    noise.into_transport_mode().map_err(|_| Unreachable)
}

/// Up to 1.0.4 the payload speaks first, in plain text: its state line.
fn is_old_payload(reply: &[u8]) -> bool {
    reply.starts_with(b"IDLE\n") || reply.starts_with(b"GAME ")
}

fn send_record<S: Write>(stream: &mut S, noise: &mut TransportState, data: &[u8]) -> Result<(), ConsoleError> {
    let mut record = vec![0u8; 2 + data.len() + TAG];
    let n = noise.write_message(data, &mut record[2..]).map_err(|_| ConsoleError::Unreachable)?;
    record[..2].copy_from_slice(&(n as u16).to_be_bytes());
    stream.write_all(&record).map_err(|_| ConsoleError::Unreachable)
}

fn read_record<S: Read>(stream: &mut S, noise: &mut TransportState) -> Result<Vec<u8>, ConsoleError> {
    let mut head = [0u8; 2];
    stream.read_exact(&mut head).map_err(|_| ConsoleError::Unreachable)?;
    let len = u16::from_be_bytes(head) as usize;
    if !(TAG..=MAX_PLAIN + TAG).contains(&len) {
        return Err(ConsoleError::Unreachable);
    }
    let mut sealed = vec![0u8; len];
    stream.read_exact(&mut sealed).map_err(|_| ConsoleError::Unreachable)?;
    let mut data = vec![0u8; len];
    let n = noise.read_message(&sealed, &mut data).map_err(|_| ConsoleError::Unreachable)?;
    data.truncate(n);
    Ok(data)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::net::{TcpListener, TcpStream};

    const CODE: &str = "ABCDEFGHJKLMNPQRSTUV";

    /// Answers one connection with `reply`, after reading what the app sends first.
    fn plain_server(reply: &'static [u8]) -> TcpStream {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let addr = listener.local_addr().unwrap();
        std::thread::spawn(move || {
            let (mut s, _) = listener.accept().unwrap();
            let mut hello = [0u8; HANDSHAKE];
            s.read_exact(&mut hello).unwrap();
            let _ = s.write_all(reply);
        });
        let stream = TcpStream::connect(addr).unwrap();
        stream.set_read_timeout(Some(std::time::Duration::from_secs(5))).unwrap();
        stream
    }

    #[test]
    fn a_code_can_be_typed_loosely() {
        let key = PairingKey::from_code(CODE).unwrap();
        assert!(PairingKey::from_code(" abcd-efgh-jklm-npqr-stuv ") == Some(key.clone()));
        assert!(PairingKey::from_code("BBCD-EFGH-JKLM-NPQR-STUV").unwrap() != key);
        for bad in ["", "ABCD", "ABCDEFGHJKLMNPQRSTU0", "ABCDEFGHJKLMNPQRSTUVW", "ÄBCDEFGHJKLMNPQRSTU"] {
            assert!(PairingKey::from_code(bad).is_none(), "{bad}");
        }
    }

    #[test]
    fn the_key_is_never_printed() {
        assert_eq!(format!("{:?}", PairingKey::from_code(CODE)), "Some(PairingKey)");
    }

    #[test]
    fn an_old_payload_is_refused() {
        let key = PairingKey::from_code(CODE).unwrap();
        for reply in [&b"IDLE\n"[..], b"GAME PPSA01444 120\n"] {
            assert_eq!(ask(&mut plain_server(reply), &key, "STATE"), Err(ConsoleError::OldPayload));
        }
    }

    #[test]
    fn something_pretending_to_be_the_console_is_refused() {
        let key = PairingKey::from_code(CODE).unwrap();
        assert_eq!(ask(&mut plain_server(&[7; HANDSHAKE]), &key, "STATE"), Err(ConsoleError::WrongCode));
        assert_eq!(ask(&mut plain_server(b""), &key, "STATE"), Err(ConsoleError::WrongCode));
    }
}

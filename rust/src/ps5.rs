//! Talking to the presence payload running on the PS5 (port 8000).
//!
//! The connection is encrypted (link.rs).
//!
//! Every answer starts with the state line: "IDLE" or "GAME <title id> <seconds>".
//! Commands (STATE, which adds nothing, PARAM, DISC, EDEN, FW) add their own lines after it.

use crate::link::{self, ConsoleError, PairingKey};
use serde_json::Value;
use std::net::{TcpStream, ToSocketAddrs};
use std::time::Duration;

#[derive(Debug, Clone, PartialEq)]
pub struct GameState {
    pub title_id: String,
    pub elapsed: i64,
}

/// Where the console is, and the key to talk to it.
#[derive(Debug, Clone)]
pub struct Console {
    pub host: String,
    pub port: u16,
    pub key: PairingKey,
}

fn connect(console: &Console, timeout: f64) -> Result<TcpStream, ConsoleError> {
    let timeout = Duration::from_secs_f64(timeout);
    let addrs = (console.host.as_str(), console.port).to_socket_addrs().map_err(|_| ConsoleError::Unreachable)?;
    for addr in addrs {
        if let Ok(stream) = TcpStream::connect_timeout(&addr, timeout) {
            let _ = stream.set_read_timeout(Some(timeout));
            let _ = stream.set_write_timeout(Some(timeout));
            return Ok(stream);
        }
    }
    Err(ConsoleError::Unreachable)
}

pub fn parse_game(line: &str) -> Result<Option<GameState>, ConsoleError> {
    let words: Vec<&str> = line.split_whitespace().collect();
    match words.as_slice() {
        ["IDLE", ..] => Ok(None),
        ["GAME", id, elapsed, ..] => Ok(Some(GameState {
            title_id: id.to_string(),
            elapsed: elapsed.parse().map_err(|_| ConsoleError::Unreachable)?,
        })),
        _ => Err(ConsoleError::Unreachable),
    }
}

pub fn fetch_state(console: &Console) -> Result<Option<GameState>, ConsoleError> {
    let data = fetch_raw(console, "STATE", 3.0)?;
    let state = parse_game(data.lines().next().unwrap_or(""))?;
    log::trace!("polled {}:{} -> {state:?}", console.host, console.port);
    Ok(state)
}

/// Send one command and return everything the payload answers.
pub fn fetch_raw(console: &Console, command: &str, timeout: f64) -> Result<String, ConsoleError> {
    Ok(String::from_utf8_lossy(&fetch_bytes(console, command, timeout)?).into_owned())
}

/// The running game's param.json. None when the console sent no file, which
/// is the normal case for PS4 titles.
pub fn fetch_param(console: &Console) -> Result<Option<Value>, ConsoleError> {
    let data = fetch_raw(console, "PARAM", 3.0)?;
    let (line, rest) = data.split_once('\n').unwrap_or((&data, ""));
    log::debug!("PARAM reply: state line {}, {} bytes of JSON", crate::logger::repr(line), rest.len());
    Ok(serde_json::from_str(rest).ok())
}

#[derive(Debug, Clone, Default)]
pub struct DiscInfo {
    /// "BD", "DVD" or "NONE"
    pub kind: String,
    /// From the Blu-ray's own metadata, if it has any.
    pub name: Option<String>,
    /// A 4K Ultra HD Blu-ray.
    pub uhd: bool,
    /// The disc's volume name, e.g. "THE_BACKROOMS".
    pub label: Option<String>,
    /// The payload's whole answer, for the log.
    pub raw: String,
}

/// What movie disc is in the drive. None when the payload is older and
/// doesn't know the command.
pub fn fetch_disc(console: &Console, debug: bool) -> Result<Option<DiscInfo>, ConsoleError> {
    let data = fetch_raw(console, if debug { "DISCDEBUG" } else { "DISC" }, 5.0)?;
    let mut info: Option<DiscInfo> = None;
    for line in data.lines().skip(1) {
        let (key, value) = line.split_once(' ').unwrap_or((line, ""));
        let value = value.trim();
        match (key, info.as_mut()) {
            ("TYPE", _) => {
                info = Some(DiscInfo {
                    kind: if value.is_empty() { "NONE".into() } else { value.into() },
                    ..Default::default()
                })
            }
            ("NAME", Some(i)) if !value.is_empty() => i.name = Some(value.into()),
            ("FORMAT", Some(i)) => i.uhd = value == "UHD",
            ("LABEL", Some(i)) if !value.is_empty() => i.label = Some(value.into()),
            _ => {}
        }
    }
    if let Some(i) = info.as_mut() {
        i.raw = data.clone();
    }
    log::debug!("DISC reply: {} -> {info:?}", crate::logger::repr(&data));
    Ok(info)
}

/// The console's firmware, e.g. "13.42". None from an older payload.
pub fn fetch_firmware(console: &Console) -> Result<Option<String>, ConsoleError> {
    let data = fetch_raw(console, "FW", 5.0)?;
    for line in data.lines().skip(1) {
        let (key, value) = line.split_once(' ').unwrap_or((line, ""));
        if key == "FW" && !value.trim().is_empty() {
            return Ok(Some(value.trim().to_string()));
        }
    }
    Ok(None)
}

/// Like fetch_raw, but the answer as bytes (for the icon's PNG).
fn fetch_bytes(console: &Console, command: &str, timeout: f64) -> Result<Vec<u8>, ConsoleError> {
    link::ask(&mut connect(console, timeout)?, &console.key, command)
}

/// The lines after the state line, as (key, rest) pairs.
fn reply_lines(data: &str) -> impl Iterator<Item = (&str, &str)> {
    data.lines().skip(1).map(|line| line.split_once(' ').unwrap_or((line, "")))
}

/// The title's icon file on the console, as "size-modified", to notice when it
/// changes. Ok(None) when the console has no icon for it, or the payload is too
/// old to say.
pub fn fetch_icon_info(console: &Console, title_id: &str) -> Result<Option<String>, ConsoleError> {
    let data = fetch_raw(console, &format!("ICONINFO {title_id}"), 5.0)?;
    for (key, rest) in reply_lines(&data) {
        if key == "ICON" && rest.trim() != "NONE" {
            let mut parts = rest.split_whitespace();
            if let (Some(size), Some(modified)) = (parts.next(), parts.next()) {
                return Ok(Some(format!("{size}-{modified}")));
            }
        }
    }
    Ok(None)
}

/// The title's icon (a PNG) and its "size-modified".
pub fn fetch_icon(console: &Console, title_id: &str) -> Result<Option<(Vec<u8>, String)>, ConsoleError> {
    let data = fetch_bytes(console, &format!("ICON {title_id}"), 15.0)?;
    // The state line, then "ICON <size> <modified>", then the PNG.
    let mut lines = data.splitn(3, |b| *b == b'\n');
    let (_, header, png) = (lines.next(), lines.next(), lines.next());
    let (Some(header), Some(png)) = (header, png) else { return Ok(None) };
    let header = String::from_utf8_lossy(header);
    let mut parts = header.split_whitespace();
    if parts.next() != Some("ICON") {
        return Ok(None);
    }
    let (Some(size), Some(modified)) = (parts.next(), parts.next()) else { return Ok(None) };
    let size: usize = size.parse().unwrap_or(0);
    if size == 0 || png.len() != size || !png.starts_with(b"\x89PNG") {
        log::debug!("icon for {title_id}: expected {size} bytes of PNG, got {}", png.len());
        return Ok(None);
    }
    Ok(Some((png.to_vec(), format!("{size}-{modified}"))))
}

/// What the payload said when asked to upload an icon.
#[derive(Debug, PartialEq)]
pub enum ConsoleUpload {
    /// The address, and how long the host keeps it in seconds (0 = for good).
    Url(String, i64),
    /// It tried and couldn't (no icon, no internet, host refused).
    Failed(String),
    /// A payload from before the UPLOAD command.
    Unsupported,
}

/// skip: image hosts not to use (ones Discord can't load pictures from).
pub fn upload_on_console(console: &Console, title_id: &str, skip: &[String]) -> Result<ConsoleUpload, ConsoleError> {
    let command = if skip.is_empty() { format!("UPLOAD {title_id}") } else { format!("UPLOAD {title_id} {}", skip.join(",")) };
    // Uploading takes the console a few seconds; with every host down, under a
    // minute (5 s to connect, 15 s to answer, three hosts).
    let data = fetch_raw(console, &command, 70.0)?;
    for (key, rest) in reply_lines(&data) {
        match key {
            "URL" => {
                let mut parts = rest.split_whitespace();
                if let Some(url) = parts.next().and_then(crate::covers::take_url) {
                    let ttl = parts.next().and_then(|t| t.parse().ok()).unwrap_or(0);
                    return Ok(ConsoleUpload::Url(url, ttl));
                }
            }
            "ERROR" => return Ok(ConsoleUpload::Failed(rest.trim().to_string())),
            _ => {}
        }
    }
    Ok(ConsoleUpload::Unsupported)
}

//! The app's encrypted connection against the payload's own code (payload/link.c),
//! built for this PC with `make -C payload/test`. Run with:
//! cargo test --test payload_link -- --ignored

use presence5::link::{ConsoleError, PairingKey};
use presence5::ps5::{fetch_firmware, fetch_icon, fetch_raw, fetch_state, Console};
use std::io::{BufRead, BufReader, Read, Write};
use std::net::{TcpListener, TcpStream};
use std::process::{Child, Command, Stdio};
use std::sync::{Arc, Mutex};

const SERVER: &str = concat!(env!("CARGO_MANIFEST_DIR"), "/../payload/test/build/link_server");

struct Server {
    child: Child,
    port: u16,
    code: String,
}

impl Server {
    fn start() -> Server {
        let made = Command::new(SERVER).arg("code").output().expect("run make -C payload/test first");
        let code = String::from_utf8(made.stdout).unwrap().trim().to_string();
        let mut child = Command::new(SERVER).args(["serve", &code]).stdout(Stdio::piped()).spawn().unwrap();
        let mut port = String::new();
        BufReader::new(child.stdout.as_mut().unwrap()).read_line(&mut port).unwrap();
        Server { child, port: port.trim().parse().unwrap(), code }
    }

    fn console(&self, code: &str) -> Console {
        Console { host: "127.0.0.1".into(), port: self.port, key: PairingKey::from_code(code).unwrap() }
    }
}

impl Drop for Server {
    fn drop(&mut self) {
        let _ = self.child.kill();
        let _ = self.child.wait();
    }
}

/// Stands between the app and the payload and keeps what goes through.
/// `flip`: changes one bit of that byte of the payload's answer.
fn man_in_the_middle(to: u16, flip: Option<usize>) -> (u16, Arc<Mutex<Vec<u8>>>, Arc<Mutex<Vec<u8>>>) {
    let listener = TcpListener::bind("127.0.0.1:0").unwrap();
    let port = listener.local_addr().unwrap().port();
    let (up, down) = (Arc::new(Mutex::new(Vec::new())), Arc::new(Mutex::new(Vec::new())));
    let (up2, down2) = (up.clone(), down.clone());
    std::thread::spawn(move || {
        let (app, _) = listener.accept().unwrap();
        let console = TcpStream::connect(("127.0.0.1", to)).unwrap();
        let (mut a, mut c) = (app.try_clone().unwrap(), console.try_clone().unwrap());
        std::thread::spawn(move || pass(&mut a, &mut c, &up2, None));
        let (mut a, mut c) = (app, console);
        pass(&mut c, &mut a, &down2, flip);
        let _ = a.shutdown(std::net::Shutdown::Both);
    });
    (port, up, down)
}

fn pass(from: &mut TcpStream, to: &mut TcpStream, seen: &Mutex<Vec<u8>>, flip: Option<usize>) {
    let mut buf = [0u8; 4096];
    while let Ok(n) = from.read(&mut buf) {
        if n == 0 {
            break;
        }
        let start = seen.lock().unwrap().len();
        if let Some(i) = flip.filter(|i| (start..start + n).contains(i)) {
            buf[i - start] ^= 1;
        }
        seen.lock().unwrap().extend_from_slice(&buf[..n]);
        if to.write_all(&buf[..n]).is_err() {
            break;
        }
    }
}

fn contains(data: &[u8], text: &[u8]) -> bool {
    data.windows(text.len()).any(|w| w == text)
}

#[test]
#[ignore = "needs make -C payload/test"]
fn the_app_and_the_payload_understand_each_other() {
    let s = Server::start();
    let console = s.console(&s.code);
    let state = fetch_state(&console).unwrap().unwrap();
    assert_eq!((state.title_id.as_str(), state.elapsed), ("PPSA01444", 77));
    assert_eq!(fetch_firmware(&console).unwrap().as_deref(), Some("14.42"));
    // Bigger than one record.
    let (png, version) = fetch_icon(&console, "PPSA01444").unwrap().unwrap();
    assert_eq!((png.len(), version.as_str()), (300_000, "300000-5"));
    assert!(png.iter().enumerate().skip(4).all(|(i, b)| *b == (i * 7) as u8));
}

#[test]
#[ignore = "needs make -C payload/test"]
fn a_wrong_code_gets_nothing_and_does_not_stop_the_payload() {
    let s = Server::start();
    let wrong = if s.code.starts_with('A') { "B" } else { "A" }.to_string() + &s.code[1..];
    assert_eq!(fetch_state(&s.console(&wrong)), Err(ConsoleError::WrongCode));
    let mut unpaired = s.console(&s.code);
    unpaired.key = PairingKey::none();
    assert_eq!(fetch_state(&unpaired), Err(ConsoleError::WrongCode));
    // What used to stop the payload, and a caller that never says anything.
    let mut plain = TcpStream::connect(("127.0.0.1", s.port)).unwrap();
    plain.write_all(b"QUIT\n").unwrap();
    let mut answer = Vec::new();
    let _ = plain.read_to_end(&mut answer);
    assert!(answer.is_empty());
    assert!(fetch_state(&s.console(&s.code)).is_ok());
}

#[test]
#[ignore = "needs make -C payload/test"]
fn nothing_readable_crosses_the_network() {
    let s = Server::start();
    let (port, up, down) = man_in_the_middle(s.port, None);
    let mut console = s.console(&s.code);
    console.port = port;
    assert_eq!(fetch_firmware(&console).unwrap().as_deref(), Some("14.42"));
    let (up, down) = (up.lock().unwrap().clone(), down.lock().unwrap().clone());
    assert!(up.len() > 48 && down.len() > 48);
    for secret in ["PPSA01444", "GAME", "14.42", &s.code] {
        assert!(!contains(&up, secret.as_bytes()) && !contains(&down, secret.as_bytes()), "{secret} was readable");
    }

    // Sending the recording again gets a handshake reply, but no answer.
    let mut again = TcpStream::connect(("127.0.0.1", s.port)).unwrap();
    again.write_all(&up).unwrap();
    let mut answer = Vec::new();
    let _ = again.read_to_end(&mut answer);
    assert_eq!(answer.len(), 48);
}

#[test]
#[ignore = "needs make -C payload/test"]
fn a_changed_or_cut_off_answer_is_refused() {
    let s = Server::start();
    // In the handshake, in the first record, and in the record that ends it.
    for byte in [3, 40, 55, 48 + 2 + 18 + 16 + 5] {
        let (port, ..) = man_in_the_middle(s.port, Some(byte));
        let mut console = s.console(&s.code);
        console.port = port;
        assert!(fetch_state(&console).is_err(), "byte {byte}");
    }
    assert_eq!(fetch_raw(&s.console(&s.code), "EDEN", 3.0), Err(ConsoleError::Unreachable));
}

fn get(port: u16, path: &str, host: &str) -> String {
    let mut s = TcpStream::connect(("127.0.0.1", port)).unwrap();
    s.write_all(format!("GET {path} HTTP/1.1\r\nHost: {host}\r\n\r\n").as_bytes()).unwrap();
    let mut answer = String::new();
    s.read_to_string(&mut answer).unwrap();
    answer
}

#[test]
#[ignore = "needs make -C payload/test"]
fn only_the_console_itself_can_see_the_code_on_the_page() {
    let port = TcpListener::bind("127.0.0.1:0").unwrap().local_addr().unwrap().port();
    let mut child = Command::new(SERVER)
        .args(["page", &port.to_string(), "ABCDEFGHJKLMNPQRSTUV"])
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .spawn()
        .unwrap();
    let mut up = String::new();
    BufReader::new(child.stdout.as_mut().unwrap()).read_line(&mut up).unwrap();
    let mut server = Server { child, port, code: String::new() };

    let here = format!("127.0.0.1:{port}");
    let page = get(port, "/", &here);
    assert!(page.starts_with("HTTP/1.1 200") && page.contains("ABCD-EFGH-JKLM-NPQR-STUV"), "{page}");
    assert!(page.contains("Waiting for your PC") && page.trim_end().ends_with("</html>"));
    // Not another site under its own name, nor another page.
    let forbidden = get(port, "/", &format!("evil.example:{port}"));
    assert!(forbidden.starts_with("HTTP/1.1 403") && !forbidden.contains("ABCD"));
    assert!(get(port, "/pairing.txt", &here).starts_with("HTTP/1.1 404"));

    // Not from the network, even from this very machine by its network address.
    let probe = std::net::UdpSocket::bind("0.0.0.0:0").unwrap();
    probe.connect("192.0.2.1:9").unwrap();
    let outside = probe.local_addr().unwrap().ip();
    assert!(!outside.is_loopback());
    assert!(TcpStream::connect((outside, port)).is_err());
    assert!(page.contains(&outside.to_string()), "the page shows the console's address");

    server.child.stdin.as_mut().unwrap().write_all(b"\n").unwrap();
    std::thread::sleep(std::time::Duration::from_millis(300));
    assert!(get(port, "/", &here).contains("Your PC is connected"));
}

#[test]
#[ignore = "needs make -C payload/test"]
fn a_new_payload_can_replace_the_running_one() {
    let mut s = Server::start();
    let port = s.port.to_string();
    let wrong = if s.code.starts_with('A') { "B" } else { "A" }.to_string() + &s.code[1..];
    assert!(!Command::new(SERVER).args(["quit", &port, &wrong]).status().unwrap().success());
    assert!(s.child.try_wait().unwrap().is_none());
    assert!(Command::new(SERVER).args(["quit", &port, &s.code]).status().unwrap().success());
    assert!(s.child.wait().unwrap().success());
}

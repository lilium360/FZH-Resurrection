//! WebSocket client framing (RFC 6455): shadNet's packets, one per binary message. No TLS.

use std::io::{self, Read, Write};
use std::net::TcpStream;
use std::sync::{Arc, Mutex};

pub const PATH: &str = "/shadnet";
/// A frame longer than the largest shadNet packet is refused.
const MAX_FRAME: u64 = 0x80_0000;
const MAX_HANDSHAKE_REPLY: usize = 8192;

const CONTINUATION: u8 = 0x0;
pub const TEXT: u8 = 0x1;
pub const BINARY: u8 = 0x2;
const CLOSE: u8 = 0x8;
pub const PING: u8 = 0x9;
const PONG: u8 = 0xA;

fn random<const N: usize>() -> [u8; N] {
    let mut b = [0u8; N];
    // The mask only has to differ between frames; a failing generator leaves it at zero.
    let _ = getrandom::fill(&mut b);
    b
}

fn base64(data: &[u8]) -> String {
    const ALPHABET: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut out = String::new();
    for chunk in data.chunks(3) {
        let v = (u32::from(chunk[0]) << 16) | (u32::from(*chunk.get(1).unwrap_or(&0)) << 8) | u32::from(*chunk.get(2).unwrap_or(&0));
        out.push(ALPHABET[(v >> 18) as usize] as char);
        out.push(ALPHABET[(v >> 12 & 63) as usize] as char);
        out.push(if chunk.len() > 1 { ALPHABET[(v >> 6 & 63) as usize] as char } else { '=' });
        out.push(if chunk.len() > 2 { ALPHABET[(v & 63) as usize] as char } else { '=' });
    }
    out
}

fn invalid(message: impl Into<String>) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, message.into())
}

/// Asks the server to switch protocols. Reads byte by byte: the server's first frame may follow
/// its headers at once.
pub fn handshake(stream: &mut TcpStream, host: &str, port: u16) -> io::Result<()> {
    let host_header = if port == 80 { host.to_string() } else { format!("{host}:{port}") };
    let request = format!(
        "GET {PATH} HTTP/1.1\r\nHost: {host_header}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: {}\r\nSec-WebSocket-Version: 13\r\n\r\n",
        base64(&random::<16>())
    );
    stream.write_all(request.as_bytes())?;
    let mut reply = Vec::new();
    while !reply.ends_with(b"\r\n\r\n") {
        if reply.len() >= MAX_HANDSHAKE_REPLY {
            return Err(invalid("the upgrade reply does not end"));
        }
        let mut byte = [0u8; 1];
        stream.read_exact(&mut byte)?;
        reply.push(byte[0]);
    }
    let status = String::from_utf8_lossy(reply.split(|&b| b == b'\r').next().unwrap_or_default()).into_owned();
    if !status.starts_with("HTTP/1.1 101") {
        return Err(invalid(format!("no WebSocket upgrade: {status}")));
    }
    Ok(())
}

/// One masked frame, as a client sends it.
pub fn frame(opcode: u8, payload: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(payload.len() + 14);
    out.push(0x80 | opcode);
    match payload.len() {
        n if n < 126 => out.push(0x80 | n as u8),
        n if n <= 0xffff => {
            out.push(0x80 | 126);
            out.extend((n as u16).to_be_bytes());
        }
        n => {
            out.push(0x80 | 127);
            out.extend((n as u64).to_be_bytes());
        }
    }
    let mask = random::<4>();
    out.extend(mask);
    out.extend(payload.iter().enumerate().map(|(i, b)| b ^ mask[i & 3]));
    out
}

/// The payload of the binary messages as one byte stream. Pings are answered through `writer`.
pub struct Reader {
    stream: TcpStream,
    writer: Arc<Mutex<TcpStream>>,
    payload: Vec<u8>,
    pos: usize,
}

impl Reader {
    pub fn new(stream: TcpStream, writer: Arc<Mutex<TcpStream>>) -> Reader {
        Reader { stream, writer, payload: Vec::new(), pos: 0 }
    }

    pub fn set_read_timeout(&self, timeout: Option<std::time::Duration>) -> io::Result<()> {
        self.stream.set_read_timeout(timeout)
    }

    fn read_frame(&mut self) -> io::Result<()> {
        let mut head = [0u8; 2];
        self.stream.read_exact(&mut head)?;
        let masked = head[1] & 0x80 != 0;
        let len = match head[1] & 0x7f {
            126 => {
                let mut ext = [0u8; 2];
                self.stream.read_exact(&mut ext)?;
                u64::from(u16::from_be_bytes(ext))
            }
            127 => {
                let mut ext = [0u8; 8];
                self.stream.read_exact(&mut ext)?;
                u64::from_be_bytes(ext)
            }
            n => u64::from(n),
        };
        if len > MAX_FRAME {
            return Err(invalid("frame too large"));
        }
        let mut mask = [0u8; 4];
        if masked {
            self.stream.read_exact(&mut mask)?;
        }
        let mut body = vec![0u8; len as usize];
        self.stream.read_exact(&mut body)?;
        if masked {
            body.iter_mut().enumerate().for_each(|(i, b)| *b ^= mask[i & 3]);
        }
        match head[0] & 0x0f {
            CONTINUATION | BINARY => {
                if self.pos == self.payload.len() {
                    self.payload.clear();
                    self.pos = 0;
                }
                self.payload.extend(body);
                Ok(())
            }
            PING => self.writer.lock().unwrap().write_all(&frame(PONG, &body)),
            // The answer to a text ping, and nothing else, comes as text.
            PONG | TEXT => Ok(()),
            CLOSE => Err(io::Error::new(io::ErrorKind::ConnectionAborted, "closed by the server")),
            other => Err(invalid(format!("unexpected frame type {other:#x}"))),
        }
    }
}

impl Read for Reader {
    fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        if buf.is_empty() {
            return Ok(0);
        }
        while self.pos == self.payload.len() {
            self.read_frame()?;
        }
        let n = buf.len().min(self.payload.len() - self.pos);
        buf[..n].copy_from_slice(&self.payload[self.pos..self.pos + n]);
        self.pos += n;
        Ok(n)
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;

    /// What a server does with the client's upgrade request and frames.
    pub fn accept(s: &mut TcpStream) {
        let mut request = Vec::new();
        while !request.ends_with(b"\r\n\r\n") {
            let mut byte = [0u8; 1];
            s.read_exact(&mut byte).unwrap();
            request.push(byte[0]);
        }
        let text = String::from_utf8(request).unwrap();
        assert!(text.starts_with("GET /shadnet HTTP/1.1\r\n") && text.contains("\r\nUpgrade: websocket\r\n"), "{text}");
        s.write_all(b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n\r\n").unwrap();
    }

    pub fn server_frame(opcode: u8, payload: &[u8]) -> Vec<u8> {
        let mut f = frame(opcode, payload);
        // Unmasked, as a server sends: drop the mask bit and key, restore the payload.
        let header = f.len() - payload.len() - 4;
        f[1] &= 0x7f;
        f.truncate(header);
        f.extend(payload);
        f
    }

    /// Reads one masked client frame: its opcode and payload. `None` when the client is gone.
    pub fn client_frame(s: &mut TcpStream) -> Option<(u8, Vec<u8>)> {
        let mut head = [0u8; 2];
        s.read_exact(&mut head).ok()?;
        assert_eq!(head[1] & 0x80, 0x80, "client frames are masked");
        let len = match head[1] & 0x7f {
            126 => {
                let mut ext = [0u8; 2];
                s.read_exact(&mut ext).unwrap();
                usize::from(u16::from_be_bytes(ext))
            }
            127 => {
                let mut ext = [0u8; 8];
                s.read_exact(&mut ext).unwrap();
                u64::from_be_bytes(ext) as usize
            }
            n => usize::from(n),
        };
        let mut mask = [0u8; 4];
        s.read_exact(&mut mask).unwrap();
        let mut body = vec![0u8; len];
        s.read_exact(&mut body).unwrap();
        body.iter_mut().enumerate().for_each(|(i, b)| *b ^= mask[i & 3]);
        Some((head[0] & 0x0f, body))
    }

    #[test]
    fn frames_round_trip() {
        assert_eq!(base64(b"any carnal pleas"), "YW55IGNhcm5hbCBwbGVhcw==");
        assert_eq!(base64(b"ab"), "YWI=");
        let listener = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
        let port = listener.local_addr().unwrap().port();
        let big = vec![7u8; 70_000];
        let sent = big.clone();
        let server = std::thread::spawn(move || {
            let (mut s, _) = listener.accept().unwrap();
            accept(&mut s);
            s.write_all(&server_frame(BINARY, &[1, 2, 3])).unwrap();
            s.write_all(&server_frame(PING, b"hi")).unwrap();
            s.write_all(&server_frame(BINARY, &[4; 300])).unwrap();
            s.write_all(&server_frame(BINARY, &sent)).unwrap();
            assert_eq!(client_frame(&mut s), Some((PONG, b"hi".to_vec())));
            s.write_all(&server_frame(CLOSE, &[])).unwrap();
        });
        let mut stream = TcpStream::connect(("127.0.0.1", port)).unwrap();
        handshake(&mut stream, "127.0.0.1", port).unwrap();
        let writer = Arc::new(Mutex::new(stream.try_clone().unwrap()));
        let mut reader = Reader::new(stream, writer);
        let mut got = vec![0u8; 3 + 300 + big.len()];
        reader.read_exact(&mut got).unwrap();
        assert_eq!((&got[..3], &got[3..303], &got[303..]), (&[1u8, 2, 3][..], &[4u8; 300][..], &big[..]));
        assert_eq!(reader.read(&mut [0u8; 1]).unwrap_err().kind(), io::ErrorKind::ConnectionAborted);
        server.join().unwrap();
        assert_eq!(frame(BINARY, &[0; 126])[1..4], [0x80 | 126, 0, 126]);
        assert_eq!(frame(BINARY, &big)[1], 0x80 | 127);
    }
}

//! One connection to a server, over WebSocket: the ServerInfo handshake, then a reader thread that
//! matches replies to requests by packet id and hands notifications to a callback.

use super::packet::{self, Header, HEADER_SIZE};
use super::ws;
use std::collections::HashMap;
use std::io::{Read, Write};
use std::net::{Shutdown, SocketAddr, TcpStream, ToSocketAddrs};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::mpsc::{self, RecvTimeoutError, Sender};
use std::sync::{Arc, Condvar, Mutex};
use std::time::{Duration, Instant};

#[derive(Debug, Clone, PartialEq)]
pub enum NetError {
    Unreachable(String),
    Protocol(String),
    Timeout,
    Closed,
}

#[derive(Debug, Clone, PartialEq)]
pub struct Reply {
    pub error: u8,
    pub payload: Vec<u8>,
}

pub enum Event {
    Notification(u16, Vec<u8>),
    Closed,
}

/// A ping this often keeps the connection open through proxies, and a server silent for the idle
/// time is taken for gone.
const PING_INTERVAL: Duration = Duration::from_secs(30);
/// Cloudflare answers WebSocket pings by itself and the server learns nothing of them. This text it
/// does count, and ends the session of a launcher that has stopped sending it.
const TEXT_PING: &[u8] = b"ping";
const IDLE_TIMEOUT: Duration = Duration::from_secs(90);

pub struct Connection {
    stream: TcpStream,
    writer: Arc<Mutex<TcpStream>>,
    pending: Arc<Mutex<HashMap<u64, Sender<Reply>>>>,
    next_id: AtomicU64,
    closed: Arc<(Mutex<bool>, Condvar)>,
    closing: AtomicBool,
    /// Seconds between text pings; 0 while the server has not asked for them.
    text_ping: Arc<AtomicU64>,
}

pub fn resolve(host: &str, port: u16) -> Result<Vec<SocketAddr>, NetError> {
    let addrs: Vec<SocketAddr> = (host, port)
        .to_socket_addrs()
        .map_err(|e| NetError::Unreachable(format!("cannot resolve {host}: {e}")))?
        .collect();
    if addrs.is_empty() {
        return Err(NetError::Unreachable(format!("cannot resolve {host}")));
    }
    Ok(addrs)
}

pub fn connect(host: &str, port: u16, timeout: Duration) -> Result<TcpStream, NetError> {
    let mut last = String::new();
    for addr in resolve(host, port)? {
        match TcpStream::connect_timeout(&addr, timeout) {
            Ok(s) => return Ok(s),
            Err(e) => last = e.to_string(),
        }
    }
    Err(NetError::Unreachable(last))
}

/// Whether something accepts TCP connections there.
pub fn port_open(host: &str, port: u16, timeout: Duration) -> bool {
    connect(host, port, timeout).map(|s| s.shutdown(Shutdown::Both)).is_ok()
}

fn read_packet(r: &mut impl Read) -> std::io::Result<(Header, Vec<u8>)> {
    let mut h = [0u8; HEADER_SIZE];
    r.read_exact(&mut h)?;
    let header = Header::parse(&h);
    let len = header
        .payload_len()
        .ok_or_else(|| std::io::Error::new(std::io::ErrorKind::InvalidData, "bad packet size"))?;
    let mut payload = vec![0u8; len];
    r.read_exact(&mut payload)?;
    Ok((header, payload))
}

impl Connection {
    pub fn open(
        host: &str,
        port: u16,
        timeout: Duration,
        on_event: impl Fn(Event) + Send + 'static,
    ) -> Result<Arc<Connection>, NetError> {
        let mut stream = connect(host, port, timeout)?;
        let _ = stream.set_nodelay(true);
        let keepalive = socket2::TcpKeepalive::new().with_time(Duration::from_secs(20)).with_interval(Duration::from_secs(5));
        let _ = socket2::SockRef::from(&stream).set_tcp_keepalive(&keepalive);
        stream.set_read_timeout(Some(timeout)).map_err(|e| NetError::Protocol(e.to_string()))?;
        let clone = |s: &TcpStream| s.try_clone().map_err(|e| NetError::Protocol(e.to_string()));
        let control = clone(&stream)?;
        let writer = Arc::new(Mutex::new(clone(&stream)?));
        let timed_out = |e: &std::io::Error| matches!(e.kind(), std::io::ErrorKind::WouldBlock | std::io::ErrorKind::TimedOut);
        ws::handshake(&mut stream, host, port).map_err(|e| if timed_out(&e) { NetError::Timeout } else { NetError::Protocol(e.to_string()) })?;
        let mut reader = ws::Reader::new(stream, writer.clone());
        let (header, payload) = read_packet(&mut reader).map_err(|e| match e.kind() {
            _ if timed_out(&e) => NetError::Timeout,
            _ => NetError::Protocol(format!("no ServerInfo: {e}")),
        })?;
        // Set on the handle the reader thread reads from: on Windows one set on a clone did not
        // reach it, and the session ended after `timeout` without a packet.
        reader.set_read_timeout(Some(IDLE_TIMEOUT)).map_err(|e| NetError::Protocol(e.to_string()))?;
        match packet::server_info_version(&header, &payload) {
            Some(packet::PROTOCOL_VERSION) => {}
            Some(v) => return Err(NetError::Protocol(format!("server protocol version {v}, expected 1"))),
            None => return Err(NetError::Protocol("the server did not start with ServerInfo".into())),
        }
        control.set_write_timeout(Some(timeout)).map_err(|e| NetError::Protocol(e.to_string()))?;
        let conn = Arc::new(Connection {
            writer: writer.clone(),
            stream: control,
            pending: Arc::new(Mutex::new(HashMap::new())),
            next_id: AtomicU64::new(1),
            closed: Arc::new((Mutex::new(false), Condvar::new())),
            closing: AtomicBool::new(false),
            text_ping: Arc::new(AtomicU64::new(0)),
        });
        let text_ping = conn.text_ping.clone();
        let pending = conn.pending.clone();
        let closed = conn.closed.clone();
        let ended = conn.closed.clone();
        std::thread::spawn(move || {
            let mut last = Instant::now();
            loop {
                let guard = ended.0.lock().unwrap();
                if *guard {
                    break;
                }
                let seconds = text_ping.load(Ordering::SeqCst);
                let every = if seconds == 0 { PING_INTERVAL } else { PING_INTERVAL.min(Duration::from_secs(seconds)) };
                let left = every.saturating_sub(last.elapsed());
                if !left.is_zero() {
                    // Until the ping is due, the connection ends or the interval changes.
                    drop(ended.1.wait_timeout(guard, left).unwrap());
                    continue;
                }
                drop(guard);
                last = Instant::now();
                let ping = if seconds == 0 { ws::frame(ws::PING, &[]) } else { ws::frame(ws::TEXT, TEXT_PING) };
                if writer.lock().unwrap().write_all(&ping).is_err() {
                    break;
                }
            }
        });
        std::thread::spawn(move || {
            while let Ok((header, payload)) = read_packet(&mut reader) {
                match header.kind {
                    packet::REPLY => {
                        let waiter = pending.lock().unwrap().remove(&header.id);
                        if let (Some(tx), Some((&error, rest))) = (waiter, payload.split_first()) {
                            let _ = tx.send(Reply { error, payload: rest.to_vec() });
                        }
                    }
                    packet::NOTIFICATION => on_event(Event::Notification(header.command, payload)),
                    _ => {}
                }
            }
            pending.lock().unwrap().clear();
            *closed.0.lock().unwrap() = true;
            closed.1.notify_all();
            on_event(Event::Closed);
        });
        Ok(conn)
    }

    /// The server asked for a text ping this often, or, with 0, for none: an older one closes the
    /// connection at a text message.
    pub fn ping_as_text(&self, seconds: u64) {
        let _guard = self.closed.0.lock().unwrap();
        self.text_ping.store(seconds, Ordering::SeqCst);
        self.closed.1.notify_all();
    }

    pub fn is_closed(&self) -> bool {
        *self.closed.0.lock().unwrap()
    }

    /// Whether `close` was called (the end of the connection was asked for, not suffered).
    pub fn is_closing(&self) -> bool {
        self.closing.load(Ordering::SeqCst)
    }

    pub fn request(&self, command: u16, payload: &[u8], timeout: Duration) -> Result<Reply, NetError> {
        if self.is_closed() {
            return Err(NetError::Closed);
        }
        let id = self.next_id.fetch_add(1, Ordering::SeqCst);
        let (tx, rx) = mpsc::channel();
        self.pending.lock().unwrap().insert(id, tx);
        let bytes = ws::frame(ws::BINARY, &packet::request(command, id, payload));
        if self.writer.lock().unwrap().write_all(&bytes).is_err() {
            self.pending.lock().unwrap().remove(&id);
            return Err(NetError::Closed);
        }
        match rx.recv_timeout(timeout) {
            Ok(r) => Ok(r),
            Err(RecvTimeoutError::Timeout) => {
                self.pending.lock().unwrap().remove(&id);
                Err(NetError::Timeout)
            }
            Err(RecvTimeoutError::Disconnected) => Err(NetError::Closed),
        }
    }

    fn wait_closed(&self, timeout: Duration) -> bool {
        let guard = self.closed.0.lock().unwrap();
        let (guard, _) = self.closed.1.wait_timeout_while(guard, timeout, |c| !*c).unwrap();
        *guard
    }

    /// Clean disconnect: `Terminate (1)`, after whose reply the server closes the socket. The launcher
    /// closes its side after a short wait whether the server did or not.
    pub fn close(&self) {
        self.closing.store(true, Ordering::SeqCst);
        if !self.is_closed() {
            let _ = self.request(packet::TERMINATE, &[], Duration::from_secs(3));
            self.wait_closed(Duration::from_millis(300));
        }
        let _ = self.stream.shutdown(Shutdown::Both);
        self.wait_closed(Duration::from_secs(1));
    }

    /// Drops the connection without telling the server (it is unreachable anyway).
    pub fn abort(&self) {
        self.closing.store(true, Ordering::SeqCst);
        let _ = self.stream.shutdown(Shutdown::Both);
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::net::TcpListener;
    use ws::tests::{accept, client_frame, server_frame};

    fn server_info() -> Vec<u8> {
        let mut p = vec![packet::SERVER_INFO, 0, 0, 19, 0, 0, 0];
        p.extend([0u8; 8]);
        p.extend(1u32.to_le_bytes());
        p
    }

    fn reply(command: u16, id: u64, error: u8, body: &[u8]) -> Vec<u8> {
        let mut p = packet::request(command, id, &[[error].as_slice(), body].concat());
        p[0] = packet::REPLY;
        p
    }

    #[test]
    fn replies_notifications_and_terminate_over_a_fake_server() {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let port = listener.local_addr().unwrap().port();
        let server = std::thread::spawn(move || {
            let (mut s, _) = listener.accept().unwrap();
            accept(&mut s);
            s.write_all(&server_frame(ws::BINARY, &server_info())).unwrap();
            let (opcode, bytes) = client_frame(&mut s).unwrap();
            let (h, body) = read_packet(&mut &bytes[..]).unwrap();
            assert_eq!((opcode, h.kind, h.command), (ws::BINARY, packet::REQUEST, packet::ADD_FRIEND));
            assert_eq!(packet::read_blob(&body).unwrap(), crate::shadnet::proto::friend_command("Bob"));
            let mut n = packet::request(proto_lost(), 0, &packet::blob(&crate::shadnet::proto::friend_command("Bob")));
            n[0] = packet::NOTIFICATION;
            s.write_all(&server_frame(ws::BINARY, &n)).unwrap();
            s.write_all(&server_frame(ws::BINARY, &reply(packet::ADD_FRIEND, h.id, 26, &[]))).unwrap();
            let (h, _) = read_packet(&mut &client_frame(&mut s).unwrap().1[..]).unwrap();
            assert_eq!(h.command, packet::TERMINATE);
            s.write_all(&server_frame(ws::BINARY, &reply(packet::TERMINATE, h.id, 0, &[]))).unwrap();
        });
        let (tx, rx) = mpsc::channel();
        let conn = Connection::open("127.0.0.1", port, Duration::from_secs(2), move |e| {
            let _ = tx.send(match e {
                Event::Notification(k, p) => Some((k, p)),
                Event::Closed => None,
            });
        })
        .unwrap();
        let r = conn.request(packet::ADD_FRIEND, &packet::blob(&crate::shadnet::proto::friend_command("Bob")), Duration::from_secs(2));
        assert_eq!(r, Ok(Reply { error: 26, payload: vec![] }));
        let (kind, payload) = rx.recv_timeout(Duration::from_secs(2)).unwrap().unwrap();
        assert_eq!(kind, proto_lost());
        assert_eq!(packet::read_blob(&payload).unwrap(), crate::shadnet::proto::friend_command("Bob"));
        conn.close();
        assert!(conn.is_closed());
        assert!(rx.recv_timeout(Duration::from_secs(2)).unwrap().is_none());
        server.join().unwrap();
        assert_eq!(conn.request(packet::ADD_FRIEND, &[], Duration::from_millis(100)), Err(NetError::Closed));
    }

    #[test]
    fn a_quiet_session_outlives_the_connect_timeout() {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let port = listener.local_addr().unwrap().port();
        let (done, wait) = mpsc::channel::<()>();
        let server = std::thread::spawn(move || {
            let (mut s, _) = listener.accept().unwrap();
            accept(&mut s);
            s.write_all(&server_frame(ws::BINARY, &server_info())).unwrap();
            let _ = wait.recv();
        });
        let conn = Connection::open("127.0.0.1", port, Duration::from_millis(300), |_| {}).unwrap();
        std::thread::sleep(Duration::from_millis(900));
        assert!(!conn.is_closed());
        drop(done);
        server.join().unwrap();
    }

    #[test]
    fn text_pings_only_once_the_server_asks_for_them() {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let port = listener.local_addr().unwrap().port();
        let (asked, ask) = mpsc::channel::<()>();
        let (pinged, two_pings) = mpsc::channel::<()>();
        let (done, wait) = mpsc::channel::<()>();
        let server = std::thread::spawn(move || {
            let (mut s, _) = listener.accept().unwrap();
            accept(&mut s);
            s.write_all(&server_frame(ws::BINARY, &server_info())).unwrap();
            s.set_read_timeout(Some(Duration::from_millis(1500))).unwrap();
            assert_eq!(s.peek(&mut [0u8; 1]).map_err(|e| e.kind()).ok(), None, "nothing before it is asked for");
            asked.send(()).unwrap();
            s.set_read_timeout(Some(Duration::from_secs(5))).unwrap();
            for _ in 0..2 {
                assert_eq!(client_frame(&mut s), Some((ws::TEXT, b"ping".to_vec())));
                s.write_all(&server_frame(ws::TEXT, b"pong")).unwrap();
            }
            pinged.send(()).unwrap();
            let _ = wait.recv();
        });
        let conn = Connection::open("127.0.0.1", port, Duration::from_secs(2), |_| {}).unwrap();
        ask.recv().unwrap();
        conn.ping_as_text(1);
        two_pings.recv().unwrap();
        std::thread::sleep(Duration::from_millis(200));
        assert!(!conn.is_closed(), "the answers are no packets and no fault");
        drop(done);
        server.join().unwrap();
    }

    fn proto_lost() -> u16 {
        crate::shadnet::proto::FRIEND_LOST
    }

    #[test]
    fn a_server_that_does_not_greet_is_refused() {
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let port = listener.local_addr().unwrap().port();
        let server = std::thread::spawn(move || {
            // The first is no WebSocket server, the second begins with another packet.
            let (mut s, _) = listener.accept().unwrap();
            s.write_all(&server_info()).unwrap();
            drop(s);
            let (mut s, _) = listener.accept().unwrap();
            accept(&mut s);
            s.write_all(&server_frame(ws::BINARY, &reply(0, 0, 0, &[1, 2, 3, 4]))).unwrap();
            std::thread::sleep(Duration::from_millis(200));
        });
        for _ in 0..2 {
            let r = Connection::open("127.0.0.1", port, Duration::from_secs(2), |_| {});
            assert!(matches!(r, Err(NetError::Protocol(_))));
        }
        server.join().unwrap();
        assert!(!port_open("127.0.0.1", port, Duration::from_millis(300)));
    }
}

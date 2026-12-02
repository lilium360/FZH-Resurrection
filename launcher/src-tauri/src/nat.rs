//! The player's NAT type, in PlayStation's terms, from how the router maps one UDP socket towards
//! two public STUN servers (RFC 5389 binding requests).
//!
//! Type 1: the computer holds the public address itself. Type 2: behind a router that gives the
//! socket the same public port whoever it talks to, so another player can reach it once both
//! have sent a packet. Type 3: the public port changes with the destination, so the address one
//! server sees is of no use to another player, and only a relay connects two such players.

use serde::Serialize;
use std::net::{IpAddr, Ipv4Addr, SocketAddr, SocketAddrV4, ToSocketAddrs, UdpSocket};
use std::time::{Duration, Instant};

const SERVERS: [&str; 2] = ["stun.cloudflare.com:3478", "stun.l.google.com:19302"];
const COOKIE: [u8; 4] = [0x21, 0x12, 0xa4, 0x42];
const TRIES: u32 = 2;
const WAIT: Duration = Duration::from_millis(1200);

#[derive(Serialize, Debug, PartialEq, Eq, Clone, Copy)]
pub struct Nat {
    /// 1, 2 or 3; 0 when no STUN server answered (no connection, or UDP is blocked).
    #[serde(rename = "type")]
    pub kind: u8,
}

fn request(transaction: &[u8; 12]) -> [u8; 20] {
    let mut packet = [0u8; 20];
    packet[1] = 0x01;
    packet[4..8].copy_from_slice(&COOKIE);
    packet[8..].copy_from_slice(transaction);
    packet
}

/// The mapped address of a binding success response to `transaction`.
fn mapped(packet: &[u8], transaction: &[u8; 12]) -> Option<SocketAddrV4> {
    if packet.len() < 20 || packet[..2] != [0x01, 0x01] || packet[4..8] != COOKIE || packet[8..20] != transaction[..] {
        return None;
    }
    let end = packet.len().min(20 + usize::from(u16::from_be_bytes([packet[2], packet[3]])));
    let mut plain = None;
    let mut pos = 20;
    while pos + 4 <= end {
        let kind = u16::from_be_bytes([packet[pos], packet[pos + 1]]);
        let len = usize::from(u16::from_be_bytes([packet[pos + 2], packet[pos + 3]]));
        let value = packet.get(pos + 4..pos + 4 + len).filter(|_| pos + 4 + len <= end)?;
        // Family 1 is IPv4: one reserved byte, the family, the port, the address.
        if (kind == 0x0020 || kind == 0x0001) && len >= 8 && value[1] == 0x01 {
            let mut raw = [0u8; 6];
            raw.copy_from_slice(&value[2..8]);
            if kind == 0x0020 {
                raw.iter_mut().enumerate().for_each(|(i, b)| *b ^= COOKIE[if i < 2 { i } else { i - 2 }]);
            }
            let address = SocketAddrV4::new(Ipv4Addr::new(raw[2], raw[3], raw[4], raw[5]), u16::from_be_bytes([raw[0], raw[1]]));
            if kind == 0x0020 {
                return Some(address);
            }
            plain = Some(address);
        }
        pos += 4 + ((len + 3) & !3);
    }
    plain
}

fn ask(socket: &UdpSocket, server: SocketAddr) -> Option<SocketAddrV4> {
    for _ in 0..TRIES {
        let mut transaction = [0u8; 12];
        getrandom::fill(&mut transaction).ok()?;
        socket.send_to(&request(&transaction), server).ok()?;
        let until = Instant::now() + WAIT;
        let mut buf = [0u8; 512];
        while let Some(left) = until.checked_duration_since(Instant::now()).filter(|d| !d.is_zero()) {
            socket.set_read_timeout(Some(left)).ok()?;
            match socket.recv_from(&mut buf) {
                Ok((n, from)) if from == server => {
                    if let Some(address) = mapped(&buf[..n], &transaction) {
                        return Some(address);
                    }
                }
                Ok(_) => {}
                Err(_) => break,
            }
        }
    }
    None
}

fn ipv4(name: &str) -> Option<SocketAddr> {
    name.to_socket_addrs().ok()?.find(SocketAddr::is_ipv4)
}

/// The address this computer sends from towards `server`.
fn local_ip(server: SocketAddr) -> Option<IpAddr> {
    let probe = UdpSocket::bind((Ipv4Addr::UNSPECIFIED, 0)).ok()?;
    probe.connect(server).ok()?;
    Some(probe.local_addr().ok()?.ip())
}

fn classify(local: Option<IpAddr>, seen: &[SocketAddrV4]) -> Nat {
    let kind = match seen {
        [] => 0,
        [first, ..] if local == Some(IpAddr::V4(*first.ip())) => 1,
        [first, rest @ ..] if rest.iter().all(|other| other == first) => 2,
        _ => 3,
    };
    Nat { kind }
}

pub fn detect() -> Nat {
    detect_with(&SERVERS)
}

fn detect_with(servers: &[&str]) -> Nat {
    let Ok(socket) = UdpSocket::bind((Ipv4Addr::UNSPECIFIED, 0)) else { return Nat { kind: 0 } };
    let servers: Vec<SocketAddr> = servers.iter().filter_map(|name| ipv4(name)).collect();
    let seen: Vec<SocketAddrV4> = servers.iter().filter_map(|server| ask(&socket, *server)).collect();
    classify(servers.first().and_then(|server| local_ip(*server)), &seen)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn answer(transaction: &[u8], kind: u16, address: SocketAddrV4) -> Vec<u8> {
        let mut value = vec![0, 1];
        value.extend(address.port().to_be_bytes());
        value.extend(address.ip().octets());
        if kind == 0x0020 {
            for (i, b) in value[2..].iter_mut().enumerate() {
                *b ^= COOKIE[if i < 2 { i } else { i - 2 }];
            }
        }
        // An attribute to skip first, with padding.
        let mut body = vec![0x80, 0x22, 0, 3, b'a', b'b', b'c', 0];
        body.extend(kind.to_be_bytes());
        body.extend((value.len() as u16).to_be_bytes());
        body.extend(value);
        let mut packet = vec![0x01, 0x01];
        packet.extend((body.len() as u16).to_be_bytes());
        packet.extend(COOKIE);
        packet.extend(transaction);
        packet.extend(body);
        packet
    }

    /// A STUN server on the loopback that tells every client it is seen at `says`.
    fn server(says: SocketAddrV4, kind: u16) -> String {
        let socket = UdpSocket::bind("127.0.0.1:0").unwrap();
        let name = socket.local_addr().unwrap().to_string();
        std::thread::spawn(move || {
            let mut buf = [0u8; 64];
            while let Ok((n, from)) = socket.recv_from(&mut buf) {
                assert_eq!((n, &buf[..2], &buf[4..8]), (20, &[0u8, 1][..], &COOKIE[..]));
                socket.send_to(&answer(&buf[8..20], kind, says), from).unwrap();
            }
        });
        name
    }

    #[test]
    fn reads_the_mapped_address() {
        let t = [7u8; 12];
        let address = SocketAddrV4::new(Ipv4Addr::new(203, 0, 113, 9), 40_001);
        assert_eq!(mapped(&answer(&t, 0x0020, address), &t), Some(address));
        assert_eq!(mapped(&answer(&t, 0x0001, address), &t), Some(address));
        assert_eq!(mapped(&answer(&[8u8; 12], 0x0020, address), &t), None);
        let whole = answer(&t, 0x0020, address);
        assert_eq!(mapped(&whole[..whole.len() - 3], &t), None);
        assert_eq!(mapped(&request(&t), &t), None);
    }

    #[test]
    fn types() {
        let a = SocketAddrV4::new(Ipv4Addr::new(203, 0, 113, 9), 40_001);
        let b = SocketAddrV4::new(Ipv4Addr::new(203, 0, 113, 9), 40_002);
        let home = Some(IpAddr::V4(Ipv4Addr::new(192, 168, 1, 20)));
        assert_eq!(classify(home, &[]).kind, 0);
        assert_eq!(classify(Some(IpAddr::V4(*a.ip())), &[a, a]).kind, 1);
        assert_eq!(classify(home, &[a, a]).kind, 2);
        assert_eq!(classify(home, &[a]).kind, 2);
        assert_eq!(classify(home, &[a, b]).kind, 3);
    }

    #[test]
    fn asks_the_servers() {
        let a = SocketAddrV4::new(Ipv4Addr::new(203, 0, 113, 9), 40_001);
        let b = SocketAddrV4::new(Ipv4Addr::new(203, 0, 113, 9), 40_002);
        let (s1, s2, s3) = (server(a, 0x0020), server(a, 0x0001), server(b, 0x0020));
        assert_eq!(detect_with(&[&s1, &s2]).kind, 2);
        assert_eq!(detect_with(&[&s1, &s3]).kind, 3);
        let me = SocketAddrV4::new(Ipv4Addr::LOCALHOST, 5);
        assert_eq!(detect_with(&[&server(me, 0x0020)]).kind, 1);
        // Nothing listens here.
        let silent = UdpSocket::bind("127.0.0.1:0").unwrap().local_addr().unwrap().to_string();
        assert_eq!(detect_with(&[&silent]).kind, 0);
    }
}

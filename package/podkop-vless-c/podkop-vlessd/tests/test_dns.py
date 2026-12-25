import socket, struct

def dns_query(domain, qtype=1):
    tid = 0x1234
    hdr = struct.pack("!HHHHHH", tid, 0x0100, 1, 0, 0, 0)
    q = b"".join(bytes([len(p)]) + p.encode() for p in domain.split(".")) + b"\x00"
    pkt = hdr + q + struct.pack("!HH", qtype, 1)
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(3)
    s.sendto(pkt, ("127.0.0.1", 15353))
    resp, _ = s.recvfrom(1500)
    s.close()
    ancount = struct.unpack("!H", resp[6:8])[0]
    if ancount > 0 and qtype == 1:
        ip = socket.inet_ntoa(resp[-4:])
        return ancount, ip
    return ancount, None

for d in ["fakeip.podkop.fyi", "www.youtube.com", "www.facebook.com", "example.com"]:
    ac, ip = dns_query(d, 1)
    print(f"  A    {d:22s} -> answers={ac} ip={ip}")
ac6, _ = dns_query("www.youtube.com", 28)
print(f"  AAAA www.youtube.com        -> answers={ac6} (expected 0)")

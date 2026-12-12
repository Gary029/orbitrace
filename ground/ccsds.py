"""
ccsds.py - decode Orbitrace's downlink: CCSDS Space Packets (CCSDS 133.0-B-2) carrying
ECSS PUS-C telemetry (ECSS-E-ST-70-41C) with a CRC-16-CCITT packet error control field.
The ground trusts nothing it cannot check: structure, length and CRC are verified before
the payload is used.
"""
import json

APID_ORBITRACE = 200
SERVICES = {(5, 1): "event, informative", (5, 2): "event, low severity", (5, 3): "event, medium severity",
            (5, 4): "event, high severity", (3, 25): "housekeeping parameter report"}


def crc16_ccitt(data: bytes) -> int:
    c = 0xFFFF
    for b in data:
        c ^= b << 8
        for _ in range(8):
            c = ((c << 1) ^ 0x1021) & 0xFFFF if c & 0x8000 else (c << 1) & 0xFFFF
    return c


def decode(pkt: bytes) -> dict:
    """Return the packet's fields, or raise ValueError saying what is wrong."""
    if len(pkt) < 6 + 13 + 2:
        raise ValueError(f"packet too short ({len(pkt)} octets)")
    w1, w2, dlen = int.from_bytes(pkt[0:2], "big"), int.from_bytes(pkt[2:4], "big"), int.from_bytes(pkt[4:6], "big")
    version, ptype, shf, apid = w1 >> 13, (w1 >> 12) & 1, (w1 >> 11) & 1, w1 & 0x7FF
    seqflags, seq = w2 >> 14, w2 & 0x3FFF
    if version != 0 or ptype != 0 or not shf:
        raise ValueError(f"not a CCSDS TM packet with a secondary header (version {version}, type {ptype}, shf {shf})")
    if dlen + 7 != len(pkt):
        raise ValueError(f"length field says {dlen + 7} octets, packet has {len(pkt)}")
    crc_rx = int.from_bytes(pkt[-2:], "big")
    crc_ok = crc16_ccitt(pkt[:-2]) == crc_rx
    sh = pkt[6:19]
    pus_version, svc, sub = sh[0] >> 4, sh[1], sh[2]
    msg_count, dest = int.from_bytes(sh[3:5], "big"), int.from_bytes(sh[5:7], "big")
    secs, frac = int.from_bytes(sh[7:11], "big"), int.from_bytes(sh[11:13], "big")
    ident = int.from_bytes(pkt[19:21], "big")
    payload = pkt[21:-2]
    rec = json.loads(payload.decode("utf-8")) if crc_ok else None
    return {"apid": apid, "seq": seq, "seq_flags": seqflags, "pus_version": pus_version,
            "service": svc, "subtype": sub, "pus": f"TM[{svc},{sub}]", "kind": SERVICES.get((svc, sub), "unknown"),
            "msg_count": msg_count, "destination": dest, "time_s": secs + frac / 65536,
            "id": ident, "crc_ok": crc_ok, "octets": len(pkt), "rec": rec}

"""
ccsds.py - decode Orbitrace's downlink: CCSDS Space Packets (CCSDS 133.0-B-2) carrying
ECSS PUS-C telemetry (ECSS-E-ST-70-41C) with a CRC-16-CCITT packet error control field.
The ground trusts nothing it cannot check: structure, length and CRC are verified before
the payload is used.
"""
import json

APID_ORBITRACE = 200
SERVICES = {(5, 1): "event, informative", (5, 2): "event, low severity", (5, 3): "event, medium severity",
            (5, 4): "event, high severity", (3, 25): "housekeeping parameter report",
            (1, 1): "acceptance success", (1, 2): "acceptance failure", (1, 3): "start of execution",
            (1, 7): "completion success", (1, 8): "completion failure", (17, 2): "are-you-alive report",
            (19, 7): "event-action status report", (9, 2): "CUC time report"}
# services whose data is an event or structure ID followed by Orbitrace's JSON record
JSON_DATA = {(5, 1), (5, 2), (5, 3), (5, 4), (3, 25)}
FAILURE_CODES = {1: "CRC error", 2: "length error", 3: "wrong APID or not a TC", 4: "service not supported",
                 5: "bad application data", 6: "unknown ID"}
EVENT_CAUSES = {0x0101: "cpu_hog", 0x0102: "priority_inversion", 0x0103: "slow_server", 0x0104: "lock_holder",
                0x0107: "hung", 0x0108: "runaway"}


def encode_tc(seq: int, svc: int, sub: int, data: bytes = b"", ack: int = 0b1001, source: int = 1) -> bytes:
    """A CCSDS TC Space Packet, APID 200, with the PUS-C TC secondary header and CRC-16.
    ack flags: 8 acceptance, 4 start, 2 progress, 1 completion (failures are always reported)."""
    body = bytes([0x20 | (ack & 0x0F), svc, sub, source >> 8, source & 0xFF]) + data
    total = 6 + len(body) + 2
    w1 = (0 << 13) | (1 << 12) | (1 << 11) | APID_ORBITRACE          # version 0, TC, sec hdr
    w2 = (3 << 14) | (seq & 0x3FFF)
    hdr = w1.to_bytes(2, "big") + w2.to_bytes(2, "big") + (total - 7).to_bytes(2, "big")
    pkt = hdr + body
    return pkt + crc16_ccitt(pkt).to_bytes(2, "big")


def _binary(svc, sub, d: bytes) -> dict:
    if svc == 1 and len(d) >= 4:
        r = {"req_apid": int.from_bytes(d[0:2], "big") & 0x7FF, "req_seq": int.from_bytes(d[2:4], "big") & 0x3FFF}
        if len(d) >= 6:
            r["code"] = int.from_bytes(d[4:6], "big")
            r["failure"] = FAILURE_CODES.get(r["code"], "unknown")
        return r
    if (svc, sub) == (19, 7) and d:
        n = d[0]
        return {"ea": {EVENT_CAUSES.get(int.from_bytes(d[1 + 3 * i:3 + 3 * i], "big"), hex(int.from_bytes(d[1 + 3 * i:3 + 3 * i], "big"))):
                       d[3 + 3 * i] for i in range(n) if 4 + 3 * i <= len(d)}}
    if (svc, sub) == (9, 2) and len(d) >= 7:
        return {"onboard_s": int.from_bytes(d[1:5], "big") + int.from_bytes(d[5:7], "big") / 65536}
    return {}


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
    if (svc, sub) in JSON_DATA:
        ident = int.from_bytes(pkt[19:21], "big")
        rec = json.loads(pkt[21:-2].decode("utf-8")) if crc_ok else None
    else:
        ident = 0
        rec = _binary(svc, sub, pkt[19:-2]) if crc_ok else None
    return {"apid": apid, "seq": seq, "seq_flags": seqflags, "pus_version": pus_version,
            "service": svc, "subtype": sub, "pus": f"TM[{svc},{sub}]", "kind": SERVICES.get((svc, sub), "unknown"),
            "msg_count": msg_count, "destination": dest, "time_s": secs + frac / 65536,
            "id": ident, "crc_ok": crc_ok, "octets": len(pkt), "rec": rec}

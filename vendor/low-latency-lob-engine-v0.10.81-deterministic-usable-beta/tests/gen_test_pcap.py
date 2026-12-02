import struct
import argparse

def internet_checksum(data):
    if len(data) % 2:
        data += b'\x00'
    total = sum((data[i] << 8) | data[i + 1] for i in range(0, len(data), 2))
    while total >> 16:
        total = (total & 0xffff) + (total >> 16)
    return (~total) & 0xffff

def eth_ipv4_udp(vlan, payload, src_mac=b'\x02'*6, dst_mac=b'\x03'*6,
                  src_ip='10.0.0.1', dst_ip='239.1.1.1', src_port=30000, dst_port=30001):
    def ip_to_bytes(ip):
        return bytes(int(x) for x in ip.split('.'))

    udp_len = 8 + len(payload)
    udp_hdr = struct.pack('>HHHH', src_port, dst_port, udp_len, 0)
    udp_payload = udp_hdr + payload

    ip_total_len = 20 + len(udp_payload)
    src_ip_bytes = ip_to_bytes(src_ip)
    dst_ip_bytes = ip_to_bytes(dst_ip)
    ip_hdr = struct.pack('>BBHHHBBH4s4s',
                          0x45, 0, ip_total_len, 0, 0, 64, 17, 0,
                          src_ip_bytes, dst_ip_bytes)
    ip_checksum = internet_checksum(ip_hdr)
    ip_hdr = struct.pack('>BBHHHBBH4s4s',
                          0x45, 0, ip_total_len, 0, 0, 64, 17, ip_checksum,
                          src_ip_bytes, dst_ip_bytes)

    eth = dst_mac + src_mac
    if vlan:
        eth += struct.pack('>HH', 0x8100, 0x0001) + struct.pack('>H', 0x0800)
    else:
        eth += struct.pack('>H', 0x0800)

    return eth + ip_hdr + udp_payload


def mold_packet(session, seq, messages):
    hdr = session.ljust(10).encode('ascii') + struct.pack('>QH', seq, len(messages))
    body = b''.join(struct.pack('>H', len(m)) + m for m in messages)
    return hdr + body


def mold_heartbeat(session, seq):
    return session.ljust(10).encode('ascii') + struct.pack('>QH', seq, 0x0000)


def itch_stock_directory(stock_locate, stock, round_lot_size, trading_state):
    return struct.pack('>cIH Q 8s cc I c c c'.replace(' ', ''),
                        b'R', stock_locate, 0, 0,
                        stock.ljust(8).encode('ascii'),
                        b'Q', b' ',
                        round_lot_size, b'Y', b'C', trading_state.encode('ascii'))


def itch_add_order(stock_locate, order_id, side, shares, stock, price):
    return struct.pack('>cIH Q Q c I 8s I'.replace(' ', ''),
                        b'A', stock_locate, 0, 0,
                        order_id, side.encode('ascii'), shares,
                        stock.ljust(8).encode('ascii'), price)


def itch_order_delete(order_id):
    return struct.pack('>cIH Q Q'.replace(' ', ''),
                        b'D', 1, 0, 0, order_id)


def pcap_packet_record(payload, ts_sec=1690000000, ts_usec=0):
    return struct.pack('<IIII', ts_sec, ts_usec, len(payload), len(payload)) + payload


def build(output='test_capture.pcap'):
    session = 'TESTSESS01'
    # The isolated legacy adapter uses the prototype's bounded direct index.
    # Keep this synthetic fixture inside that declared test capacity; true
    # opaque Nasdaq references are covered by the bounded-failure tests.
    order_id = 123456

    # Packet 1 (VLAN-tagged): sequence 1-2 -> Stock Directory + Add Order
    msg_r = itch_stock_directory(1, 'TEST', 100, 'T')
    msg_a = itch_add_order(1, order_id, 'B', 100, 'TEST', 1000000)
    mold1 = mold_packet(session, 1, [msg_r, msg_a])
    frame1 = eth_ipv4_udp(vlan=True, payload=mold1)

    # Packet 2 (no VLAN): sequence jumps 3 -> 4 (deliberate gap of 1),
    # carries an Order Delete for the order just added.
    msg_d = itch_order_delete(order_id)
    mold2 = mold_packet(session, 4, [msg_d])
    frame2 = eth_ipv4_udp(vlan=False, payload=mold2)

    # Packet 3: heartbeat, no ITCH messages.
    mold3 = mold_heartbeat(session, 5)
    frame3 = eth_ipv4_udp(vlan=False, payload=mold3)

    global_hdr = struct.pack('<IHHiIII', 0xa1b2c3d4, 2, 4, 0, 0, 65535, 1)

    with open(output, 'wb') as f:
        f.write(global_hdr)
        f.write(pcap_packet_record(frame1))
        f.write(pcap_packet_record(frame2))
        f.write(pcap_packet_record(frame3))


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', default='test_capture.pcap')
    args = parser.parse_args()
    build(args.output)
    print(f"wrote {args.output}")

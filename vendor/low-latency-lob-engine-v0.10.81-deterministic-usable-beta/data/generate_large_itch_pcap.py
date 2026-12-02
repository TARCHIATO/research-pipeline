#!/usr/bin/env python3
"""Generate a deterministic, large MoldUDP64/ITCH PCAP for latency tests.

The layouts match include/protocol/ItchMessages.h in this repository. This is
synthetic benchmark data, not a byte-for-byte Nasdaq-certified feed encoder.
"""
import argparse
import os
import random
import socket
import struct
from dataclasses import dataclass

STOCKS = [(101, b"AAPL    ", 150000000), (102, b"MSFT    ", 330000000),
          (103, b"NVDA    ", 875000000), (104, b"AMZN    ", 185000000),
          (105, b"TSLA    ", 240000000), (106, b"META    ", 500000000),
          (107, b"AMD     ", 165000000), (108, b"INTC    ", 32000000)]


@dataclass
class Order:
    locate: int
    stock: bytes
    side: bytes
    shares: int
    price: int


class Generator:
    def __init__(self, seed):
        self.rng = random.Random(seed)
        self.next_order = 1000000
        self.match = 10000000
        self.timestamp_ns = 9 * 3600 * 1000000000
        self.orders = {}

    def ts(self):
        self.timestamp_ns += self.rng.randint(50, 5000)
        return self.timestamp_ns

    def stock(self):
        return self.rng.choice(STOCKS)

    def add(self, attributed=False):
        locate, ticker, mid = self.stock()
        side = self.rng.choice((b"B", b"S"))
        shares = self.rng.choice((100, 200, 300, 500, 1000, 2000, 5000))
        price = max(1, mid + self.rng.randint(-300, 300) * 100)
        oid = self.next_order
        self.next_order += 1
        self.orders[oid] = Order(locate, ticker, side, shares, price)
        common = (locate, 0, self.ts(), oid, side, shares, ticker, price)
        if attributed:
            return struct.pack("!cIHQQcI8sI4s", b"F", *common, b"GSCO")
        return struct.pack("!cIHQQcI8sI", b"A", *common)

    def mutate(self):
        oid = self.rng.choice(tuple(self.orders))
        order = self.orders[oid]
        action = self.rng.random()
        if action < .36:
            amount = self.rng.randint(1, order.shares)
            result = struct.pack("!cIHQQI", b"X", order.locate, 0, self.ts(), oid, amount)
            order.shares -= amount
            if order.shares == 0:
                del self.orders[oid]
            return result
        if action < .62:
            amount = self.rng.randint(1, order.shares)
            result = struct.pack("!cIHQQIQ", b"E", order.locate, 0, self.ts(), oid, amount, self.match)
            self.match += 1
            order.shares -= amount
            if order.shares == 0:
                del self.orders[oid]
            return result
        if action < .78:
            del self.orders[oid]
            return struct.pack("!cIHQQ", b"D", order.locate, 0, self.ts(), oid)
        if action < .91:
            new_oid = self.next_order
            self.next_order += 1
            new_shares = self.rng.choice((100, 200, 500, 1000, 2000))
            new_price = max(1, order.price + self.rng.randint(-100, 100) * 100)
            result = struct.pack("!cIHQQQII", b"U", order.locate, 0, self.ts(), oid,
                                 new_oid, new_shares, new_price)
            del self.orders[oid]
            self.orders[new_oid] = Order(order.locate, order.stock, order.side, new_shares, new_price)
            return result
        self.match += 1
        return struct.pack("!cIHQQcI8sIQ", b"P", order.locate, 0, self.ts(), oid,
                           order.side, self.rng.randint(100, 5000), order.stock, order.price, self.match)

    def trade(self):
        locate, ticker, mid = self.stock()
        self.match += 1
        if self.rng.random() < .8:
            return struct.pack("!cIHQQcI8sIQ", b"P", locate, 0, self.ts(), self.next_order,
                               self.rng.choice((b"B", b"S")), self.rng.randint(1, 20) * 100,
                               ticker, mid, self.match)
        return struct.pack("!cIHQQ8sIQc", b"Q", locate, 0, self.ts(), self.rng.randint(1, 20) * 100,
                           ticker, mid, self.match, self.rng.choice((b"O", b"C", b"I")))

    def halt_state(self):
        locate, ticker, _ = self.stock()
        return struct.pack("!cIHQ8scc4s", b"H", locate, 0, self.ts(), ticker,
                           self.rng.choice((b"T", b"P", b"Q")), b" ", b"MKT1")

    def directories(self):
        return [struct.pack("!cIHQ8sccIcccc", b"R", locate, 0, self.ts(), ticker,
                            b"Q", b"N", 100, b"N", b"Q", b"T", b" ")
                for locate, ticker, _ in STOCKS]

    def next_message(self, index):
        if index % 997 == 0:
            return self.halt_state()
        if index % 251 == 0:
            return self.trade()
        if len(self.orders) < 32 or self.rng.random() < .42:
            return self.add(index % 7 == 0)
        return self.mutate()


def ethernet_ipv4_udp(payload, packet_index):
    """Build one Ethernet + IPv4 + UDP frame without third-party packages."""
    dst_mac = bytes.fromhex("01005e000001")
    src_mac = bytes.fromhex("020000000001")
    src_ip = socket.inet_aton("10.0.0.10")
    dst_ip = socket.inet_aton("239.255.0.1")
    src_port, dst_port = 40000, 1234
    udp = struct.pack("!HHHH", src_port, dst_port, 8 + len(payload), 0) + payload
    ip_total_length = 20 + len(udp)
    ip_id = packet_index & 0xFFFF
    ip = struct.pack("!BBHHHBBH4s4s", 0x45, 0, ip_total_length, ip_id, 0,
                     64, 17, 0, src_ip, dst_ip)
    checksum = 0
    for offset in range(0, len(ip), 2):
        checksum += (ip[offset] << 8) | ip[offset + 1]
    checksum = (~((checksum & 0xFFFF) + (checksum >> 16))) & 0xFFFF
    ip = ip[:10] + struct.pack("!H", checksum) + ip[12:]
    return dst_mac + src_mac + struct.pack("!H", 0x0800) + ip + udp


def generate(output, count, seed, per_packet):
    rng = Generator(seed)
    os.makedirs(os.path.dirname(output) or ".", exist_ok=True)
    # PCAP global header: little-endian, microsecond timestamps, Ethernet link type.
    writer = open(output, "wb")
    writer.write(struct.pack("<IHHIIII", 0xA1B2C3D4, 2, 4, 0, 0, 65535, 1))
    pending = rng.directories()
    sequence = 1
    emitted = 0
    while emitted < count:
        while len(pending) < per_packet and emitted + len(pending) < count:
            pending.append(rng.next_message(emitted + len(pending)))
        batch, pending = pending[:per_packet], pending[per_packet:]
        mold = struct.pack("!10sQH", b"SYNTHETIC1", sequence, len(batch))
        mold += b"".join(struct.pack("!H", len(message)) + message for message in batch)
        packet = ethernet_ipv4_udp(mold, emitted // per_packet)
        timestamp_us = 1_700_000_000_000_000 + emitted
        writer.write(struct.pack("<IIII", timestamp_us // 1_000_000, timestamp_us % 1_000_000,
                                 len(packet), len(packet)))
        writer.write(packet)
        sequence += len(batch)
        emitted += len(batch)
    writer.close()
    print(f"generated {emitted:,} messages in {output}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", default="data/large_itch.pcap")
    parser.add_argument("--messages", type=int, default=1_000_000)
    parser.add_argument("--messages-per-packet", type=int, default=24)
    parser.add_argument("--seed", type=int, default=42)
    args = parser.parse_args()
    if args.messages <= 0 or not 1 <= args.messages_per_packet <= 200:
        parser.error("messages must be positive; messages-per-packet must be 1..200")
    generate(args.output, args.messages, args.seed, args.messages_per_packet)


if __name__ == "__main__":
    main()

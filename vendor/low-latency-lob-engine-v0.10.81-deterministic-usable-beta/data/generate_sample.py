from scapy.all import PcapWriter, Ether, IP, UDP, Raw
import os

# Ensure the output directory exists before generating the capture file
os.makedirs("data", exist_ok=True)

# Create a PCAP writer configured to overwrite any existing capture file
writer = PcapWriter("data/sample.pcap", append=False, sync=True)

# Generate a deterministic set of synthetic network packets
for i in range(100):
    # Build an Ethernet frame containing:
    #   - An IPv4 packet addressed to a multicast destination
    #   - A UDP segment targeting port 1234
    #   - A fixed-size raw payload of 64 bytes
    packet = Ether()/IP(dst="224.0.0.1")/UDP(dport=1234)/Raw(load=b"X" * 64)

    # Serialize the packet and append it to the PCAP capture
    writer.write(packet)

# Finalize the PCAP file and release writer resources
writer.close()

print("sample.pcap file generated successfully")
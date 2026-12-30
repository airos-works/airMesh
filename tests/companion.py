"""Local TCP MeshCore radio fixture for exercising the real UI in QEMU."""
import socketserver
import struct
import time


def stamp(age=0):
    return struct.pack('<I', int(time.time()) - age)


def peer(n, name, kind=1):
    return (bytes([3]) + bytes([n])*32 + bytes([kind, 0, 255]) + bytes(64)
            + name.encode().ljust(32, b'\0') + stamp(600)
            + struct.pack('<ii', -42880000, 147330000) + stamp(600))


class Companion(socketserver.StreamRequestHandler):
    def send(self, *frames):
        data = b''.join(b'>' + struct.pack('<H', len(f)) + f for f in frames)
        self.wfile.write(data[:2])
        self.wfile.write(data[2:])

    def handle(self):
        contacts = [peer(10, 'Riley'), peer(11, 'South Ridge', 2), peer(12, 'Sam'),
                    peer(13, 'Field group', 3)]
        channels = [b'Public', b'#hobart', b'Field team'] + [b'']*37
        keys = [bytes([n + 1])*16 if n < 3 else bytes(16) for n in range(40)]
        inbox = [bytes([17, 244, 0, 0, 0, 1, 0]) + stamp(200) + b'Riley: Anyone near the lookout?',
                 bytes([16, 10, 0, 0]) + bytes([10])*6 + b'\xff\x00' + stamp(80) + b'Can you hear me?',
                 bytes([17, 12, 0, 0, 0, 0, 0]) + stamp(20) + b'Sam: Just got here. Signal is good.']
        name = b'Field Tag'
        while True:
            h = self.rfile.read(3)
            if not h:
                return
            assert h[0] == 60
            b = self.rfile.read(int.from_bytes(h[1:], 'little'))
            op = b[0]
            print('op', op, len(b), flush=True)
            if op == 1:
                self.send(bytes([5, 1, 17, 22]) + bytes(range(32)) + bytes(12)
                          + struct.pack('<IIBB', 915800, 250000, 10, 5) + name)
            elif op == 22:
                self.send(bytes([13, 14, 175, 40]) + bytes(16)
                          + b'Simulated WisMesh Tag'.ljust(40, b'\0') + b'fixture'.ljust(22, b'\0'))
            elif op == 4:
                self.send(bytes([2, len(contacts), 0, 0, 0]), *contacts, b'\4'+stamp())
            elif op == 31:
                self.send(bytes([18, b[1]]) + channels[b[1]].ljust(32, b'\0') + keys[b[1]])
            elif op == 32:
                channels[b[1]] = b[2:34].rstrip(b'\0')
                keys[b[1]] = b[34:]
                self.send(b'\0')
            elif op == 20:
                self.send(struct.pack('<BHII', 12, 3950, 32, 256))
            elif op == 56:
                self.send(bytes([24, b[1]]) + bytes(30))
            elif op == 10:
                self.send(inbox.pop(0) if inbox else b'\x0a')
            elif op in (2, 26):
                self.send(b'\6\0ABCD' + struct.pack('<I', 5000))
                time.sleep(.25)
                self.send(b'\x82ABCD' + struct.pack('<I', 250))
            elif op == 3:
                inbox.append(bytes([17, 8, 0, 0, b[2], 1, 0]) + stamp() + b'Riley: Received.')
                self.send(b'\x83', b'\0')
            elif op == 39:
                local = len(b) == 4
                if not local:
                    self.send(b'\6\0ABCD' + struct.pack('<I', 5000))
                prefix = bytes(range(6)) if local else b[4:10]
                self.send(bytes([139, 0]) + prefix + bytes([1, 116, 1, 139, 2, 103, 0, 230]))
            elif op == 66:
                self.send(b'\x1d' + name)
            else:
                if op == 8:
                    name = b[1:]
                if op in (9, 15):
                    contacts = [p for p in contacts if p[1:33] != b[1:33]]
                    if op == 9:
                        contacts.append(b'\3' + b[1:] + stamp())
                self.send(b'\0')


if __name__ == '__main__':
    socketserver.ThreadingTCPServer.allow_reuse_address = True
    with socketserver.ThreadingTCPServer(('127.0.0.1', 5000), Companion) as server:
        server.serve_forever()

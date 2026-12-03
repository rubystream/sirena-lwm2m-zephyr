import errno
import socket
import struct
import threading
import time

from servers.base import HarnessError

ETH_P_ALL = 0x0003
ETHERTYPE_IPV4 = 0x0800
IPPROTO_UDP = 17
COAP_METHODS = {1: "get", 2: "post", 3: "put", 4: "delete"}


class BootstrapWire:
    """The requests the bootstrap server sends to the client.

    The observer reads the frames of the TAP device the client runs on and
    keeps the CoAP requests that come from the CoAP port of the bootstrap
    server. It is the record of the server: the steps of the sequence are the
    requests the server sent.
    """

    def __init__(self, interface, port):
        self.interface = interface
        self.port = port
        self.methods = []
        self._socket = None
        self._thread = None
        self._running = False

    def start(self):
        self._socket = socket.socket(socket.AF_PACKET, socket.SOCK_RAW, socket.ntohs(ETH_P_ALL))
        self._socket.bind((self.interface, 0))
        self._socket.settimeout(0.2)
        self._running = True
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()

    def stop(self):
        self._running = False
        if self._thread is not None:
            self._thread.join(timeout=5)
            self._thread = None
        if self._socket is not None:
            self._socket.close()
            self._socket = None

    def check_steps(self, expected):
        missing = [step for step in expected if step not in self.methods]
        if missing:
            raise HarnessError("the bootstrap server sent no " + ", no ".join(missing) +
                               " to the client, it sent " + ", ".join(self.methods))

    def _run(self):
        while self._running:
            try:
                frame = self._socket.recv(2048)
            except socket.timeout:
                continue
            except OSError as error:
                if error.errno == errno.ENETDOWN:
                    time.sleep(0.05)
                    continue
                break
            step = self._step(frame)
            if step is not None:
                self.methods.append(step)

    def _step(self, frame):
        if len(frame) < 14 + 20 + 8 + 2:
            return None
        if struct.unpack_from("!H", frame, 12)[0] != ETHERTYPE_IPV4:
            return None
        ip_header = frame[14]
        if ip_header >> 4 != 4:
            return None
        if frame[14 + 9] != IPPROTO_UDP:
            return None
        source_port = struct.unpack_from("!H", frame, 14 + 20)[0]
        if source_port != self.port:
            return None
        coap = frame[14 + (ip_header & 0x0F) * 4 + 8:]
        if (coap[0] >> 4) & 0x03 > 1:
            return None
        return COAP_METHODS.get(coap[1])

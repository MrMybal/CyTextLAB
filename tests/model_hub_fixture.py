"""Run the native integration test against a loopback-only model mirror."""

from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import struct
import subprocess
import sys
from threading import Thread
import time


HEADER = b'{"fixture":{"dtype":"F32","shape":[1],"data_offsets":[0,4]}}'
FILES = {
    "/model.safetensors": struct.pack("<Q", len(HEADER)) + HEADER + bytes(4),
    "/tokenizer.model": b"test tokenizer",
}


class Mirror(BaseHTTPRequestHandler):
    def do_GET(self):
        data = FILES.get(self.path)
        if data is None:
            self.send_error(404)
            return
        # Keep the first installation running long enough for a second request to join.
        time.sleep(1.5)
        self.send_response(200)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def log_message(self, *_):
        pass


if __name__ == "__main__":
    with ThreadingHTTPServer(("127.0.0.1", 0), Mirror) as mirror:
        worker = Thread(target=mirror.serve_forever, daemon=True)
        worker.start()
        try:
            url = f"http://127.0.0.1:{mirror.server_port}"
            result = subprocess.run([*sys.argv[1:], url], timeout=75)
        finally:
            mirror.shutdown()
            worker.join()
    raise SystemExit(result.returncode)

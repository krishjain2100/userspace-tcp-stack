# usage: test_server.py PORT FILE
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

PORT = int(sys.argv[1])
with open(sys.argv[2], "rb") as f:
    CONTENT = f.read()
CHUNK_SIZE = 7001


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_GET(self):
        self.close_connection = True
        if self.path == "/continue":
            self.wfile.write(b"HTTP/1.1 100 Continue\r\n\r\n")

        self.send_response(200)
        self.send_header("Connection", "close")
        if self.path == "/chunked":
            self.send_header("transfer-encoding", "Chunked")
            self.end_headers()
            self.send_chunks()
        elif self.path == "/truncated":
            self.send_header("Content-Length", "5000")
            self.end_headers()
            self.wfile.write(b"x" * 100)
        else:  # no length, ends at close
            self.end_headers()
            self.wfile.write(CONTENT)

    def send_chunks(self):
        for start in range(0, len(CONTENT), CHUNK_SIZE):
            chunk = CONTENT[start:start + CHUNK_SIZE]
            self.wfile.write(b"%x;extension=1\r\n" % len(chunk) + chunk + b"\r\n")
        self.wfile.write(b"0\r\nTrailer: ignored\r\n\r\n")


ThreadingHTTPServer(("", PORT), Handler).serve_forever()

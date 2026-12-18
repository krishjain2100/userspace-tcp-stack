# usage: awkward_client.py half_request | tiny_window | lost_window_update
import fcntl
import socket
import struct
import subprocess
import sys
import termios
import time

SERVER = ("10.10.3.10", 8080)


def connect(receive_buffer=None):
    sock = socket.socket()
    if receive_buffer:
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, receive_buffer)
    sock.settimeout(25)
    sock.connect(SERVER)
    return sock


def request(sock, path):
    sock.sendall(f"GET {path} HTTP/1.1\r\n\r\n".encode())


def read_all(sock):
    data = b""
    try:
        while part := sock.recv(65536):
            data += part
    except OSError:
        pass
    return data


def body_matches(response, filename):
    with open(filename, "rb") as f:
        return response.partition(b"\r\n\r\n")[2] == f.read()


def unread_bytes(sock):
    return struct.unpack("i", fcntl.ioctl(sock, termios.FIONREAD, b"\0" * 4))[0]


def wait_until_stalled(sock):
    # no new data for 1.5s
    unread, since = -1, time.time()
    while time.time() - since < 1.5:
        now_unread = unread_bytes(sock)
        if now_unread != unread:
            unread, since = now_unread, time.time()
        time.sleep(0.02)
    return unread


def set_client_to_server_blocked(blocked):
    action = "-I" if blocked else "-D"
    subprocess.run(["ip", "netns", "exec", "r1", "iptables", action, "FORWARD",
                    "-p", "tcp", "-j", "DROP"], check=True)


def half_request():
    sock = connect()
    sock.sendall(b"GET / HT")
    sock.shutdown(socket.SHUT_WR)
    start = time.time()
    read_all(sock)
    return time.time() - start < 3


def tiny_window():
    sock = connect(receive_buffer=1)
    request(sock, "/medium.bin")
    return body_matches(read_all(sock), "/www/medium.bin")


def lost_window_update():
    sock = connect(receive_buffer=20000)
    request(sock, "/big.bin")
    unread = wait_until_stalled(sock)
    set_client_to_server_blocked(True)
    start = sock.recv(unread, socket.MSG_WAITALL)
    time.sleep(0.2)  # window update gets dropped here
    set_client_to_server_blocked(False)
    return body_matches(start + read_all(sock), "/www/big.bin")


scenario = {f.__name__: f for f in (half_request, tiny_window, lost_window_update)}[sys.argv[1]]
print("ok" if scenario() else "failed")

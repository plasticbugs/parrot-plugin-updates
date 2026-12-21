"""test/wifi/tnfsserv.py DIR PORTFILE [--log FILE] [--plain | --silent]

A TNFS server for the kit's tests, on 127.0.0.1 at a free UDP port, which
it writes to PORTFILE once it is listening. It serves DIR, read-only:
files (MOUNT, UMOUNT, STAT, OPEN, READ, CLOSE) and folders (OPENDIR,
READDIR, CLOSEDIR, and the extended OPENDIRX and READDIRX). test/run.sh's
fujinet test serves a folder with it to the adapter's model (test/wifi),
for cvnet_stat(), tnfs:// fetches and cvnet_dir_open().

--log FILE   a line for each request, and the status it answered (- for
             none): "MOUNT /", "OPENDIRX '/' /games 0", "READDIRX 0", ...
--plain      an older server: OPENDIRX and READDIRX answer ENOSYS, so the
             adapter lists with OPENDIR, READDIR and STAT
--silent     a server that doesn't answer OPENDIRX or READDIRX at all

The TNFSServer class is Parrot Wi-Fi's (the parrot-wifi repository,
tests/fujiserv.py, v022 28faeb6; MIT, model/LICENSE), with the log file
added: written from the TNFS protocol document (spectranet's
tnfs-protocol.md).
"""
import fnmatch
import os
import socket
import struct
import sys
import threading


class TNFSServer:
    """Read-only, one directory tree. lose_every: drop every Nth datagram
    in. dirx: 1 has OPENDIRX and READDIRX, 0 answers them ENOSYS (an older
    server), 2 doesn't answer them at all. log: a line per request.

    OPENDIRX: the document names its option, sort and entry flags without
    their values, so this server takes the defaults whatever the options
    say (hidden and special entries left out, folders first, then by name,
    any case), applies the pattern to files only, and sends 0 for every
    entry's flags. READDIRX fills 512 bytes of entries at most."""

    def __init__(self, root, port=0, lose_every=0, dirx=1, log_file=None):
        self.root = os.path.abspath(root)
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(("127.0.0.1", port))
        self.port = self.sock.getsockname()[1]
        self.lose_every = lose_every
        self.dirx = dirx
        self.count = 0
        self.sessions = {}          # sid -> {"files": {fd: file}, "dirs": {h: [entries, pos]}, "last": ...}
        self.next_sid = 0x1234
        self.reads = self.dups = self.mounts = self.umounts = 0
        self.log = []               # "MOUNT /", "OPENDIRX '/' /games", ...
        self.log_file = log_file    # and a line for each in this file

    def start(self):
        threading.Thread(target=self.run, daemon=True).start()
        return self

    def path(self, p):
        full = os.path.abspath(os.path.join(self.root, p.lstrip("/")))
        return full if full.startswith(self.root) else None

    def run(self):
        while True:
            d, addr = self.sock.recvfrom(2048)
            self.count += 1
            if self.lose_every and self.count % self.lose_every == 0:
                continue
            if len(d) < 4:
                continue
            sid, seq, cmd = struct.unpack("<HBB", d[:4])
            s = self.sessions.get(sid)
            if s and s["last"] and s["last"][0] == seq and s["last"][1] == cmd:
                self.dups += 1
                self.sock.sendto(s["last"][2], addr)
                continue
            n = len(self.log)
            reply = self.answer(sid, seq, cmd, d[4:])
            if self.log_file:
                with open(self.log_file, "a") as f:
                    for line in self.log[n:]:
                        f.write("%s %s\n" % (line, "-" if reply is None else "%d" % reply[4]))
            if reply is None:
                continue
            s = self.sessions.get(struct.unpack("<H", reply[:2])[0])
            if s is not None:
                s["last"] = (seq, cmd, reply)
            self.sock.sendto(reply, addr)

    def answer(self, sid, seq, cmd, b):
        def r(status, data=b"", to=sid):
            return struct.pack("<HBBB", to, seq, cmd, status) + data
        if cmd == 0x00:                                     # MOUNT
            self.mounts += 1
            sid = self.next_sid
            self.next_sid += 1
            self.sessions[sid] = {"files": {}, "dirs": {}, "last": None}
            self.log.append("MOUNT %s" % b[2:].split(b"\0")[0].decode("latin-1"))
            return r(0, struct.pack("<BBH", 2, 1, 1000), to=sid)
        s = self.sessions.get(sid)
        if s is None:
            return r(0x1F)                                  # EBADSESSION
        name = {0x01: "UMOUNT", 0x10: "OPENDIR", 0x11: "READDIR", 0x12: "CLOSEDIR", 0x17: "OPENDIRX",
                0x18: "READDIRX", 0x21: "READ", 0x23: "CLOSE", 0x24: "STAT", 0x29: "OPEN"}.get(cmd, "0x%02X" % cmd)
        if cmd == 0x17 and len(b) >= 4:
            pat, _, rest = b[4:].partition(b"\0")
            self.log.append("OPENDIRX %r %s" % (pat.decode("latin-1"), rest.split(b"\0")[0].decode("latin-1")))
        elif cmd in (0x10, 0x24, 0x29):
            self.log.append("%s %s" % (name, b[4 if cmd == 0x29 else 0:].split(b"\0")[0].decode("latin-1")))
        else:
            self.log.append(name)
        if cmd == 0x01:                                     # UMOUNT
            self.umounts += 1
            for f in s["files"].values():
                f.close()
            out = r(0)
            del self.sessions[sid]
            return out
        if cmd == 0x24:                                     # STAT
            p = self.path(b.split(b"\0")[0].decode("latin-1"))
            if not p or not os.path.exists(p):
                return r(0x02)
            st = os.stat(p)
            mode = 0x41ED if os.path.isdir(p) else 0x81A4
            return r(0, struct.pack("<HHHIIII", mode, 0, 0, st.st_size, int(st.st_atime),
                                    int(st.st_mtime), int(st.st_ctime)) + b"\0\0")
        if cmd == 0x29:                                     # OPEN
            flags, mode = struct.unpack("<HH", b[:4])
            p = self.path(b[4:].split(b"\0")[0].decode("latin-1"))
            if not p or not os.path.isfile(p):
                return r(0x02)
            if flags & 0x0002:
                return r(0x0D)                              # read-only here
            fd = 1
            while fd in s["files"]:
                fd += 1
            s["files"][fd] = open(p, "rb")
            return r(0, bytes([fd]))
        if cmd == 0x21:                                     # READ
            fd, n = struct.unpack("<BH", b[:3])
            f = s["files"].get(fd)
            if not f:
                return r(0x09)                              # EBADF
            data = f.read(min(n, 512))
            if not data:
                return r(0x21)                              # EOF
            self.reads += 1
            return r(0, struct.pack("<H", len(data)) + data)
        if cmd == 0x23:                                     # CLOSE
            f = s["files"].pop(b[0], None)
            if f:
                f.close()
            return r(0 if f else 0x09)
        if cmd in (0x10, 0x17):                             # OPENDIR, OPENDIRX
            if cmd == 0x17 and self.dirx != 1:
                return None if self.dirx == 2 else r(0x16)
            if cmd == 0x17:
                pattern, _, rest = b[4:].partition(b"\0")
                p = self.path(rest.split(b"\0")[0].decode("latin-1"))
            else:
                p = self.path(b.split(b"\0")[0].decode("latin-1"))
            if not p or not os.path.exists(p):
                return r(0x02)
            if not os.path.isdir(p):
                return r(0x0C)                              # ENOTDIR
            names = os.listdir(p)
            if cmd == 0x10:
                entries = [".", ".."] + names               # as the directory has them
            else:
                pat = pattern.decode("latin-1")
                dirs = sorted((n for n in names if not n.startswith(".") and os.path.isdir(os.path.join(p, n))),
                              key=str.lower)
                files = sorted((n for n in names if not n.startswith(".") and not os.path.isdir(os.path.join(p, n))
                                and (not pat or fnmatch.fnmatchcase(n, pat))), key=str.lower)
                entries = dirs + files
            h = 1
            while h in s["dirs"]:
                h += 1
            s["dirs"][h] = [p, entries, 0]
            if cmd == 0x10:
                return r(0, bytes([h]))
            return r(0, struct.pack("<BH", h, len(entries)))
        if cmd in (0x11, 0x18):                             # READDIR, READDIRX
            if cmd == 0x18 and self.dirx != 1:
                return None if self.dirx == 2 else r(0x16)
            d = s["dirs"].get(b[0]) if b else None
            if not d:
                return r(0x06)                              # EBADF
            p, entries, pos = d
            if pos >= len(entries):
                return r(0x21)                              # EOF
            if cmd == 0x11:
                d[2] += 1
                return r(0, entries[pos].encode("latin-1") + b"\0")
            want = b[1] if len(b) > 1 else 0
            out, n = b"", 0
            while pos + n < len(entries) and (not want or n < want):
                name = entries[pos + n]
                st = os.stat(os.path.join(p, name))
                e = struct.pack("<BIII", 0, st.st_size & 0xFFFFFFFF, int(st.st_mtime), int(st.st_ctime))
                e += name.encode("latin-1") + b"\0"
                if n and len(out) + len(e) > 512:
                    break
                out += e
                n += 1
            d[2] = pos + n
            return r(0, struct.pack("<BBH", n, 0, pos) + out)
        if cmd == 0x12:                                     # CLOSEDIR
            return r(0 if s["dirs"].pop(b[0] if b else -1, None) else 0x06)
        return r(0x16)                                      # ENOSYS



if __name__ == "__main__":
    args = sys.argv[1:]
    log = None
    if "--log" in args:
        i = args.index("--log")
        if i + 1 >= len(args):
            sys.exit(__doc__)
        log = args[i + 1]
        del args[i:i + 2]
    dirx = 1
    for flag, v in (("--plain", 0), ("--silent", 2)):
        if flag in args:
            args.remove(flag)
            dirx = v
    if len(args) != 2 or args[0].startswith("-") or args[1].startswith("-"):
        sys.exit(__doc__)
    t = TNFSServer(args[0], dirx=dirx, log_file=log)
    with open(args[1] + ".new", "w") as f:
        f.write(str(t.port))
    os.replace(args[1] + ".new", args[1])
    t.run()

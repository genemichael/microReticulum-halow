#!/usr/bin/env python3
"""Offline transport test for a Reticulum node with two TCP client links.

Runs two Reticulum instances on this host that share nothing: no shared instance,
no AutoInterface, no internet, each with one TCP server on its own port.
  island A (port A): holds a destination with a request handler, and announces it.
  island B (port B): asks for a path to that destination, opens a link, sends a request.
The only way B can reach A is through a transport node that is a TCP client of both
ports. Point the node under test at <this host>:<port A> and <this host>:<port B>.

Usage:
  transport_island_test.py run [--port-a 4251] [--port-b 4252] [--wait 300]
      Run the test. Prints GO or NO-GO for its own starting conditions, then PASS or FAIL.
      Everything is also saved to a log file in the current directory.
  transport_island_test.py selftest
      Check this script without any hardware: first with no bridge (must find NO path,
      which shows the islands are isolated), then with a Python Reticulum bridge (must PASS).

Needs Python Reticulum (pip install rns). Does not touch the system's own Reticulum
configuration or a running rnsd.
"""
import argparse
import os
import subprocess
import sys
import tempfile
import time

APP = "islandtest"
ASPECT = "echo"
REQ_PATH = "/echo"


def write_config(cfgdir, body, transport=False):
    os.makedirs(cfgdir, exist_ok=True)
    with open(os.path.join(cfgdir, "config"), "w") as f:
        f.write("[reticulum]\n  enable_transport = %s\n  share_instance = No\n"
                "[logging]\n  loglevel = 3\n[interfaces]\n%s" % ("Yes" if transport else "No", body))


def server_iface(port):
    return ("  [[Island Server]]\n    type = TCPServerInterface\n    interface_enabled = true\n"
            "    listen_ip = 0.0.0.0\n    listen_port = %d\n" % port)


def client_iface(name, port):
    return ("  [[%s]]\n    type = TCPClientInterface\n    interface_enabled = true\n"
            "    target_host = 127.0.0.1\n    target_port = %d\n" % (name, port))


def connected_clients():
    import RNS
    n = 0
    for i in RNS.Transport.interfaces:
        if getattr(i, "parent_interface", None) is not None:
            n += 1
    return n


def role_a(cfgdir, port, hashfile):
    import RNS
    write_config(cfgdir, server_iface(port))
    RNS.Reticulum(configdir=cfgdir)
    ident = RNS.Identity()
    dest = RNS.Destination(ident, RNS.Destination.IN, RNS.Destination.SINGLE, APP, ASPECT)

    def handler(path, data, request_id, link_id, remote_identity, requested_at):
        print("A: request served on link %s" % RNS.hexrep(link_id, delimit=False), flush=True)
        return b"echo from island A"

    dest.register_request_handler(REQ_PATH, response_generator=handler, allow=RNS.Destination.ALLOW_ALL)
    with open(hashfile, "w") as f:
        f.write(dest.hash.hex())
    print("A: listening on port %d, destination %s" % (port, dest.hash.hex()), flush=True)
    last = -1
    while True:
        n = connected_clients()
        if n != last:
            print("A: clients connected: %d" % n, flush=True)
            last = n
        if n > 0:
            dest.announce()
        time.sleep(10)


def role_b(cfgdir, port, hashfile, wait):
    import RNS
    write_config(cfgdir, server_iface(port))
    RNS.Reticulum(configdir=cfgdir)
    print("B: listening on port %d" % port, flush=True)
    t0 = time.time()
    while not os.path.exists(hashfile) and time.time() - t0 < 30:
        time.sleep(0.2)
    dest_hash = bytes.fromhex(open(hashfile).read().strip())

    last = -1
    while time.time() - t0 < wait:
        n = connected_clients()
        if n != last:
            print("B: clients connected: %d" % n, flush=True)
            last = n
        if RNS.Transport.has_path(dest_hash):
            break
        if n > 0:
            RNS.Transport.request_path(dest_hash)
        time.sleep(5)
    if not RNS.Transport.has_path(dest_hash):
        print("B: RESULT no path to %s after %d s (clients connected: %d)" % (dest_hash.hex(), wait, connected_clients()), flush=True)
        sys.exit(3)
    hops = RNS.Transport.hops_to(dest_hash)
    print("B: path found, hops=%d, via interface %s" % (hops, RNS.Transport.next_hop_interface(dest_hash)), flush=True)

    ident = RNS.Identity.recall(dest_hash)
    out = RNS.Destination(ident, RNS.Destination.OUT, RNS.Destination.SINGLE, APP, ASPECT)
    result = {}

    def established(link):
        print("B: link established, rtt %.3f s" % link.rtt, flush=True)
        link.request(REQ_PATH, data=None,
                     response_callback=lambda rr: result.update(ok=rr.response),
                     failed_callback=lambda rr: result.update(fail="request failed"), timeout=30)

    link = RNS.Link(out, established_callback=established,
                    closed_callback=lambda l: result.setdefault("fail", "link closed, reason %s" % l.teardown_reason))
    t1 = time.time()
    while not result and time.time() - t1 < 60:
        time.sleep(0.2)
    if result.get("ok") == b"echo from island A":
        print("B: RESULT response received through transport: %r (hops=%d)" % (result["ok"], hops), flush=True)
        link.teardown()
        time.sleep(1)
        sys.exit(0 if hops >= 2 else 4)
    print("B: RESULT no response: %s" % (result or "timeout"), flush=True)
    sys.exit(5)


def role_bridge(cfgdir, port_a, port_b):
    import RNS
    write_config(cfgdir, client_iface("To A", port_a) + client_iface("To B", port_b), transport=True)
    RNS.Reticulum(configdir=cfgdir)
    print("BRIDGE: Python transport node up between ports %d and %d" % (port_a, port_b), flush=True)
    while True:
        time.sleep(1)


def spawn(args, logf):
    return subprocess.Popen([sys.executable, "-u", os.path.abspath(__file__)] + args,
                            stdout=logf, stderr=subprocess.STDOUT)


def run(port_a, port_b, wait, logname, with_bridge=False, expect_pass=True):
    tmp = tempfile.mkdtemp(prefix="islandtest-")
    hashfile = os.path.join(tmp, "dest.hash")
    logf = open(logname, "w")
    procs = []
    try:
        procs.append(spawn(["_a", os.path.join(tmp, "a"), str(port_a), hashfile], logf))
        time.sleep(4)
        pb = spawn(["_b", os.path.join(tmp, "b"), str(port_b), hashfile, str(wait)], logf)
        procs.append(pb)
        time.sleep(4)
        if procs[0].poll() is not None or pb.poll() is not None:
            print("NO-GO: an island failed to start (port in use?). See %s" % logname)
            return 2
        print("GO: islands up on ports %d and %d, isolated from each other and from any other Reticulum." % (port_a, port_b))
        if with_bridge:
            procs.append(spawn(["_bridge", os.path.join(tmp, "bridge"), str(port_a), str(port_b)], logf))
        else:
            print("Waiting up to %d s for a transport node to connect to both ports and carry the request..." % wait)
        rc = pb.wait()
        logf.flush()
        for line in open(logname):
            if line.startswith(("A:", "B:", "BRIDGE:")):
                print("  " + line.rstrip())
        ok = (rc == 0)
        if expect_pass:
            print("PASS: request crossed from island B to island A through the transport node." if ok
                  else "FAIL (exit %d). Log: %s" % (rc, logname))
        return 0 if ok else 1
    finally:
        for p in procs:
            if p.poll() is None:
                p.terminate()
        logf.close()


def main():
    if len(sys.argv) > 1 and sys.argv[1] == "_a":
        return role_a(sys.argv[2], int(sys.argv[3]), sys.argv[4])
    if len(sys.argv) > 1 and sys.argv[1] == "_b":
        return role_b(sys.argv[2], int(sys.argv[3]), sys.argv[4], int(sys.argv[5]))
    if len(sys.argv) > 1 and sys.argv[1] == "_bridge":
        return role_bridge(sys.argv[2], int(sys.argv[3]), int(sys.argv[4]))

    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mode", choices=["run", "selftest"])
    ap.add_argument("--port-a", type=int, default=4251)
    ap.add_argument("--port-b", type=int, default=4252)
    ap.add_argument("--wait", type=int, default=300)
    a = ap.parse_args()
    stamp = time.strftime("%Y%m%d-%H%M%S")
    if a.mode == "run":
        sys.exit(run(a.port_a, a.port_b, a.wait, "transport-island-test-%s.log" % stamp))
    print("selftest 1 of 2: no bridge. Expect NO path (islands isolated).")
    rc1 = run(a.port_a, a.port_b, 40, "transport-island-selftest1-%s.log" % stamp, expect_pass=False)
    print("  -> %s" % ("isolated, as expected" if rc1 == 1 else "UNEXPECTED: got exit %d" % rc1))
    time.sleep(2)
    print("selftest 2 of 2: Python bridge. Expect PASS.")
    rc2 = run(a.port_a, a.port_b, 120, "transport-island-selftest2-%s.log" % stamp, with_bridge=True)
    good = (rc1 == 1 and rc2 == 0)
    print("SELFTEST %s" % ("OK" if good else "FAILED"))
    sys.exit(0 if good else 1)


if __name__ == "__main__":
    main()

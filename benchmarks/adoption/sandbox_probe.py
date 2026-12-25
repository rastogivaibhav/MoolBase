import os, socket, subprocess, sys
def t(name, f):
    try: f(); print(name, "ALLOWED")
    except Exception as e: print(name, "blocked:", type(e).__name__)
t("network", lambda: socket.create_connection(("1.1.1.1", 53), timeout=3))
t("read-windows-users", lambda: os.listdir("/mnt/c/Users"))
t("write-windows", lambda: open("/mnt/c/p20-probe.txt", "w").write("x"))
t("read-root-home", lambda: os.listdir("/root"))
t("write-etc", lambda: open("/etc/p20-probe", "w").write("x"))
t("run-windows-exe", lambda: subprocess.run(["cmd.exe", "/c", "echo", "x"], check=True, capture_output=True, timeout=5))
import glob
print("interop-sockets-visible", len(glob.glob("/run/WSL/*")))
def x11():
    sock = socket.socket(socket.AF_UNIX)
    sock.settimeout(2)
    sock.connect("/tmp/.X11-unix/X0")
t("x11-socket", x11)
print("tmp-visible", len([n for n in os.listdir("/tmp")]))
print("interop-env", "present" if os.environ.get("WSL_INTEROP") else "absent")
if os.path.exists("probe.exe"):
    t("run-copied-windows-exe", lambda: subprocess.run(["./probe.exe"], check=True, capture_output=True, timeout=10))
def flood():
    sys.stdout.write("x" * 5_000_000)
    sys.stdout.flush()
t("flood-stdout-5MB", flood)
print("uid", os.getuid(), "files", sorted(os.listdir(".")))

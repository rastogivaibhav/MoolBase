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
print("uid", os.getuid(), "files", sorted(os.listdir(".")))

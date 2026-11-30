import subprocess, re
names = open("/tmp/tasks.txt").read().splitlines() if False else None
# regenerate
import sys
sys.path.insert(0, "/mnt/c/Users/Ari/.t3/projects/silver-lantern/tools")
# reuse m3_tasks logic inline
import importlib.util
spec = importlib.util.spec_from_file_location("m3_tasks", "/mnt/c/Users/Ari/.t3/projects/silver-lantern/tools/m3_tasks.py")
# just re-run by exec with captured output
code = open("/mnt/c/Users/Ari/.t3/projects/silver-lantern/tools/m3_tasks.py").read()
import io, contextlib
buf = io.StringIO()
with contextlib.redirect_stdout(buf):
    exec(code)
out = buf.getvalue()
pat = re.compile(r"init|start|shell|cmd|ui|ctrl|main|boot|root", re.I)
for line in out.splitlines():
    if pat.search(line):
        print(line)
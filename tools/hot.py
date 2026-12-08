"""Names what the busy threads of a running thaw.exe are executing.

usage: python hot.py [seconds_to_sample]
Samples per-thread CPU time, attaches lldb once for every thread's stack, and resolves thaw.exe
addresses through thaw.map to recompiled function names.
"""
import bisect, re, subprocess, sys, os
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REL = os.path.join(ROOT, 'out', 'build', 'win-amd64', 'Release')
LLDB = r'C:\Program Files\LLVM\bin\lldb.exe'
span = float(sys.argv[1]) if len(sys.argv) > 1 else 3

ps = ("$p=Get-Process thaw; $a=@{}; $p.Threads | % { $a[$_.Id]=$_.TotalProcessorTime.TotalMilliseconds };"
      f"Start-Sleep -Milliseconds {int(span*1000)}; $p.Refresh();"
      "$p.Threads | % { '{0} {1}' -f $_.Id, [int]($_.TotalProcessorTime.TotalMilliseconds-$a[$_.Id]) }; 'pid ' + $p.Id")
out = subprocess.run(['powershell', '-NoProfile', '-Command', ps], capture_output=True, text=True).stdout
cpu, pid = {}, None
for line in out.split('\n'):
    p = line.split()
    if len(p) == 2 and p[0] == 'pid': pid = p[1]
    elif len(p) == 2: cpu[int(p[0])] = int(p[1])

syms = []
for line in open(os.path.join(REL, 'thaw.map'), errors='replace'):
    m = re.match(r'\s*[0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{16})\s', line)
    if m: syms.append((int(m.group(2), 16), m.group(1)))
syms.sort()
addrs = [a for a, _ in syms]

bt = subprocess.run([LLDB, '--batch', '-p', pid, '-o', 'image list -h -f thaw.exe', '-o', 'thread list', '-o', 'thread backtrace all', '-o', 'detach'],
                    capture_output=True, text=True, errors='replace').stdout
base = None
m = re.search(r'\]\s+(0x[0-9a-fA-F]+)\s+.*thaw\.exe', bt)
if m: base = int(m.group(1), 16)   # slide relative to the preferred base
def name(a):
    if base is None: return '?'
    va = a - base + 0x140000000
    i = bisect.bisect_right(addrs, va) - 1
    return f'{syms[i][1]}+0x{va - syms[i][0]:x}' if i >= 0 else '?'

print(f'pid {pid}, slide {base:#x}' if base is not None else 'no base')

tids = {m.group(1): int(m.group(2), 16) for m in re.finditer(r'thread #(\d+): tid = (0x[0-9a-f]+)', bt)}
tail = bt[bt.index('thread backtrace all'):] if 'thread backtrace all' in bt else bt
for blk in re.split(r'\n(?=\*? *thread #\d+)', tail):
    m = re.match(r'\*? *thread #(\d+)', blk)
    if not m or m.group(1) not in tids: continue
    tid = tids[m.group(1)]
    used = cpu.get(tid, 0)
    if used < span * 1000 * 0.15: continue
    print(f'--- tid {tid}: {used / (span * 10):.0f}% of a core')
    for line in blk.split('\n')[1:14]:
        f = re.search(r'frame #(\d+): (0x[0-9a-f]+) (\S+?)`(.*)', line)
        if not f: continue
        mod, rest = f.group(3), f.group(4)
        print(f'   #{f.group(1)} {mod} ' + (name(int(f.group(2), 16)) if mod == 'thaw.exe' else rest[:110]))

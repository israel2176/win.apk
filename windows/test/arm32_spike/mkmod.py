# Wrap the lifter's IR functions in a module: declare every symbol used but not defined.
import re, sys
src = open(sys.argv[1]).read()
defined = set(re.findall(r'^define [^@]*@([\w.$]+)\(', src, re.M))
calls = {}
for m in re.finditer(r'call (\w+) @([\w.$]+)\(([^)]*)\)', src):
    ret, name, args = m.groups()
    if name in defined or name.startswith('llvm.'): continue
    types = [a.strip().split(' ')[0] for a in args.split(',') if a.strip()]
    calls.setdefault(name, (ret, types))
refs = set(re.findall(r'@([\w.$]+)', src)) - defined - set(calls)
out = [src]
for n, (r, t) in sorted(calls.items()): out.append(f'declare {r} @{n}({", ".join(t)})')
for n in sorted(refs):
    if not n.startswith('llvm.'): out.append(f'@{n} = external global i8')
attrs = set(re.findall(r'#(\d+)', src))
for a in sorted(attrs): out.append(f'attributes #{a} = {{ nounwind }}')
open(sys.argv[2], 'w').write('\n'.join(out) + '\n')
print(f'{len(defined)} defined, {len(calls)} called externals, {len(refs)} other refs', file=sys.stderr)

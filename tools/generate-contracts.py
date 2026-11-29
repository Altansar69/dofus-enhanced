"""Generates src/core/contracts.hpp: the managed declaration behind every guarded
method address the sources use (`"name", argc, 0xRVA`, or the address alone in
any other form), behind every field offset they name (`FieldAt("type", "field",
0xNN)`, `UnboxedFieldAt`), and behind every address inside a method: the direct
call or jump there, the method that contains it and the method it reaches, read
in a saved copy of the game's binary (`--binary`). An address no declaration names
(or the shared body of a generic method) is found as the only callee its declared
callers share.

The module resolves these declarations by name at run time (core/compat.cpp): on
the pinned client it compares the result with the pinned address, on any other it
uses the result. Files only: reads the sources and a
declarations file made offline from a saved copy of the game (the Contracts tool's
JSON). Never reads a game process.

    python tools/generate-contracts.py --contracts <contracts-new.json> --binary <GameAssembly.dll>
    python tools/generate-contracts.py --contracts <contracts-new.json> --binary <GameAssembly.dll> --check
"""
import argparse, bisect, collections, json, re, struct, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OUTPUT = ROOT / 'src/core/contracts.hpp'
LITERAL = re.compile(r'"([^"\n]+)"\s*,\s*(\d+)\s*,\s*(0x[0-9A-Fa-f]+)')
# One address shared by more declarations than this is code folded by the linker
# across unrelated types (trivial constructors, getters): nothing to resolve by name.
FOLDED = 8
ADDRESS = re.compile(r'0x[0-9A-Fa-f]{6,7}\b')
QUOTED = re.compile(r'"([^"\n]+)"')
# Sources whose long hexadecimal numbers are colours or flags, never addresses.
NOT_CODE = ('cursor-art.cpp', 'custom-cursor-policy.hpp', 'custom-cursor-player.hpp', 'settings.hpp', 'options-ui.cpp')
FIELD = re.compile(r'\b(FieldAt|UnboxedFieldAt|GenericFieldAt)\(\s*"([^"]+)"\s*,\s*"([^"]+)"\s*,\s*(0x[0-9A-Fa-f]+|\d+)\s*\)')


def declared(assembly, full, types):
    """(namespace, "Outer+Inner"): the namespace ends where the longest declared enclosing type begins."""
    chain = [full]
    while True:
        head = chain[0]
        cut = max(head.rfind('.'), head.rfind('+'), head.rfind('/'))
        if cut < 0 or (assembly, head[:cut]) not in types: break
        chain[0:1] = [head[:cut], head[cut + 1:]]
    space, _, top = chain[0].rpartition('.')
    return space, '+'.join([top] + chain[1:])


def split(text):
    """Top-level comma split of a parameter list."""
    parts, depth, start = [], 0, 0
    for i, c in enumerate(text):
        if c in '<([': depth += 1
        elif c in '>)]': depth -= 1
        elif c == ',' and depth == 0: parts.append(text[start:i]); start = i + 1
    if text[start:]: parts.append(text[start:])
    return parts


def simple(name):
    """The run-time class name of a declared type: no namespace, declaring type,
    generic arguments or by-reference mark (il2cpp_class_get_name of the class
    il2cpp_class_from_type gives)."""
    name = name.strip()
    suffix = ''
    while name.endswith(('&', '*')): name = name[:-1]
    while name.endswith(']'):
        cut = name.rindex('['); suffix = name[cut:] + suffix; name = name[:cut]
    depth, out = 0, []
    for c in name:
        if c == '<': depth += 1
        elif c == '>': depth -= 1
        elif depth == 0: out.append(c)
    return re.split(r'[.+/]', ''.join(out))[-1] + suffix


def normalized(signature):
    _, _, returned, params = signature.split('|', 3)
    return simple(returned) + '(' + ','.join(simple(p) for p in split(params)) + ')'


def arity(signature):
    return len(split(signature.split('|', 3)[3]))


def literal(text):
    if any(ord(c) < 32 or ord(c) > 126 for c in text): return None
    return '"' + text.replace('\\', '\\\\').replace('"', '\\"') + '"'


class Binary:
    """The saved image, read as the module reads the loaded one (core/compat.cpp):
    sections by RVA, the exception directory's function table, the named exports."""
    def __init__(self, path):
        self.data = path.read_bytes()
        pe = struct.unpack_from('<I', self.data, 0x3C)[0]
        count, optional = struct.unpack_from('<H', self.data, pe + 6)[0], struct.unpack_from('<H', self.data, pe + 20)[0]
        header = pe + 24
        assert struct.unpack_from('<H', self.data, header)[0] == 0x20B, 'not a 64-bit image'
        self.sections = [struct.unpack_from('<IIII', self.data, header + optional + 40 * i + 8) for i in range(count)]
        table, size = struct.unpack_from('<II', self.data, header + 112 + 8 * 3)
        raw = self.read(table, size)
        self.functions = [struct.unpack_from('<III', raw, i) for i in range(0, size, 12)]
        self.begins = [f[0] for f in self.functions]
        exports = struct.unpack_from('<I', self.data, header + 112)[0]
        count, functions, names, ordinals = struct.unpack('<IIII', self.read(exports + 24, 16))
        self.exports = {}
        for i in range(count):
            ordinal = struct.unpack('<H', self.read(ordinals + 2 * i, 2))[0]
            self.exports[self.text(struct.unpack('<I', self.read(names + 4 * i, 4))[0])] = \
                struct.unpack('<I', self.read(functions + 4 * ordinal, 4))[0]

    def read(self, rva, size):
        for virtualSize, address, rawSize, raw in self.sections:
            if address <= rva < address + max(virtualSize, rawSize):
                return self.data[raw + rva - address: raw + rva - address + size]
        raise ValueError('address outside the image: 0x%X' % rva)

    def text(self, rva):
        raw = self.read(rva, 256)
        return raw[:raw.index(0)].decode('ascii')

    def entry(self, rva):
        i = bisect.bisect_right(self.begins, rva) - 1
        return i if i >= 0 and self.functions[i][0] <= rva < self.functions[i][1] else None

    def root(self, i):
        """The first part of the function part `i` belongs to (chained unwind information)."""
        for _ in range(8):
            unwind = self.functions[i][2]
            head = self.read(unwind, 4)
            if not (head[0] >> 3) & 4: return i
            parent = struct.unpack('<I', self.read(unwind + 4 + ((head[2] + 1) & ~1) * 2, 4))[0]
            i = self.entry(parent)
            if i is None: return None
        return None

    def parts(self, start):
        """The parts of the function that starts at `start`: its entry and the chained ones that follow it."""
        first = self.entry(start)
        if first is None or self.functions[first][0] != start or self.root(first) != first: return []
        out = [first]
        for i in range(first + 1, min(first + 64, len(self.functions))):
            if self.root(i) != first: break
            out.append(i)
        return [self.functions[i][:2] for i in out]

    def branches(self, start, opcode, target):
        """Every `opcode rel32` of the function that reaches `target`."""
        hits = []
        for begin, end in self.parts(start):
            raw = self.read(begin, end - begin)
            for k in range(len(raw) - 4):
                if raw[k] == opcode and begin + k + 5 + struct.unpack_from('<i', raw, k + 1)[0] == target: hits.append(begin + k)
        return hits

    def callees(self, start):
        """How many direct calls the function that starts at `start` makes to each function start."""
        out = collections.Counter()
        for begin, end in self.parts(start):
            raw = self.read(begin, end - begin)
            k = raw.find(b'\xE8')
            while 0 <= k <= len(raw) - 5:
                target = begin + k + 5 + struct.unpack_from('<i', raw, k + 1)[0]
                i = self.entry(target)
                if i is not None and self.functions[i][0] == target and self.root(i) == i: out[target] += 1
                k = raw.find(b'\xE8', k + 1)
        return out

    def callers(self, target):
        """The functions (by their start) with a direct call to `target`."""
        out = set()
        for i, (begin, end, _) in enumerate(self.functions):
            raw = self.read(begin, end - begin)
            k = raw.find(b'\xE8')
            while 0 <= k <= len(raw) - 5:
                if begin + k + 5 + struct.unpack_from('<i', raw, k + 1)[0] == target:
                    root = self.root(i)
                    if root is not None: out.add(self.functions[root][0])
                    break
                k = raw.find(b'\xE8', k + 1)
        return sorted(out)

    def size(self, start):
        """Length of the function-table part that starts at `start`; 0 for a leaf without one."""
        i = self.entry(start)
        return self.functions[i][1] - start if i is not None and self.functions[i][0] == start else 0

    def branch(self, rva):
        raw = self.read(rva, 5)
        return (raw[0], rva + 5 + struct.unpack_from('<i', raw, 1)[0]) if raw[0] in (0xE8, 0xE9) else (None, None)


def common(binary, callers, floor):
    """The function starts at or above `floor` that every caller calls exactly once
    (core/compat.cpp CommonCallee)."""
    shared = None
    for start in callers:
        once = {target for target, count in binary.callees(start).items() if count == 1 and target >= floor}
        shared = once if shared is None else shared & once
    return sorted(shared or ())


# Most callers a CalleeContract names.
CALLERS = 6


def probe(binary):
    """(initialization function, its counter, its lock) from the il2cpp_init export alone,
    as core/compat.cpp derives them in the loaded image; None for what is not found once."""
    start = binary.exports.get('il2cpp_init')
    if start is None: return None, None, None
    head = binary.read(start, 64)
    if head[0] == 0xE9: init = start + 5 + struct.unpack_from('<i', head, 1)[0]
    else:
        end = head.find(b'\xC3')
        calls = [k for k in range(max(end - 4, 0)) if head[k] == 0xE8]
        if end < 0 or not calls: return None, None, None
        init = start + calls[-1] + 5 + struct.unpack_from('<i', head, calls[-1] + 1)[0]
    body = binary.read(init, 0x200)
    def operand(k, size): return init + k + size + struct.unpack_from('<i', body, k + size - 4)[0]
    locks = [operand(k, 8) for k in range(len(body) - 8) if body[k:k + 4] == b'\xF0\x0F\xB1\x0D']
    # mov eax, [count]; mov ecx, eax; inc eax; mov [count], eax
    counters = [operand(k, 6) for k in range(len(body) - 16)
                if body[k:k + 2] == b'\x8B\x05' and body[k + 6:k + 12] == b'\x8B\xC8\xFF\xC0\x89\x05' and operand(k, 6) == operand(k + 10, 6)]
    return init, counters[0] if len(counters) == 1 else None, locks[0] if len(locks) == 1 else None


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--contracts', required=True, type=Path)
    parser.add_argument('--binary', required=True, type=Path, help='saved GameAssembly.dll of the pinned client')
    parser.add_argument('--check', action='store_true', help='fail if the committed header is not the generated one')
    args = parser.parse_args()
    wanted, named, loose = {}, {}, {}
    for path in sorted((ROOT / 'src').rglob('*')):
        if path.suffix not in ('.cpp', '.hpp') or path.name in ('signatures.hpp', 'contracts.hpp', 'runtime.hpp'): continue
        text = path.read_text(encoding='utf-8')
        for m in LITERAL.finditer(text):
            address = int(m[3], 16)
            if address >= 0x500000: wanted.setdefault((address, m[1], int(m[2])), path.name)
        for m in FIELD.finditer(text):
            named.setdefault((m[1], m[2], m[3], int(m[4], 0)), []).append(path.relative_to(ROOT / 'src').as_posix())
        if path.name in NOT_CODE: continue
        for line in text.splitlines():
            code = line.split('//', 1)[0]
            for m in ADDRESS.finditer(code):
                if int(m[0], 16) >= 0x500000: loose.setdefault(int(m[0], 16), [path.name, set()])[1].update(QUOTED.findall(code))
    addresses = {k[0] for k in wanted}
    starts = collections.defaultdict(list)
    types = set()
    fieldNames = {(k[1].split(':', 1)[-1], k[2]) for k in named}
    byField = collections.defaultdict(list)
    for row in json.loads(args.contracts.read_text(encoding='utf-8')):
        if row['kind'] == 'type': types.add((row['assembly'], row['type']))
        elif row['kind'] == 'method':
            address = int(row['address'].get('RVA', '0'), 16)
            if address: starts[address].append(row)
        elif (row['type'], row['name']) in fieldNames: byField[(row['type'], row['name'])].append(row)
    counts = collections.Counter()
    binary = Binary(args.binary)

    def entry(row, address):
        """The MethodContract initializer of one declaration; None when a name is not plain ASCII."""
        space, chain = declared(row['assembly'], row['type'], types)
        fields = [literal(row['assembly']), literal(space), literal(chain), literal(row['name']), literal(normalized(row['signature']))]
        if None in fields: return None
        return '{0x%X, %s, %s, %s, %s, %d, %s, %s, %s, 0x%X}' % (
            address, fields[0], fields[1], fields[2], fields[3], arity(row['signature']), fields[4],
            'true' if '`' in row['type'] else 'false', 'true' if row['flags'] & 0x10 else 'false', binary.size(address))

    lines = []
    def emit(owners, address):
        for row in sorted(owners, key=lambda r: (r['assembly'], r['type'], r['name'], r['signature'])):
            line = entry(row, address)
            if line is None: counts['not ascii'] += 1; continue
            if '    ' + line + ',' in lines: continue
            counts['generic' if '`' in row['type'] else 'entries'] += 1
            lines.append('    ' + line + ',')
    for (address, name, argc), source in sorted(wanted.items()):
        owners = [r for r in starts.get(address, []) if r['name'] == name and arity(r['signature']) == argc]
        if not owners: counts['undeclared'] += 1; print('undeclared', hex(address), name, argc, source); continue
        if len(owners) > FOLDED: counts['folded'] += 1; continue
        emit(owners, address)
    # A method's address written in any other form: the declarations at that address,
    # those the line names when it names some.
    for address, (source, quoted) in sorted(loose.items()):
        if address in addresses or address not in starts: continue
        owners = [r for r in starts[address] if r['name'] in quoted] or starts[address]
        if len(owners) > FOLDED: counts['folded'] += 1; continue
        counts['other forms'] += 1
        emit(owners, address)

    # Addresses inside a method: a direct call or jump (or the address it returns to).
    def one(address):
        """One resolvable declaration of the method at `address`: the one the sources name, when they name one."""
        owners = sorted(starts[address], key=lambda r: ('`' in r['type'], r['name'] not in spoken[address], r['assembly'], r['type'],
                                                        r['name'], r['signature']))
        return next((line for line in (entry(r, address) for r in owners) if line), None)
    spoken = collections.defaultdict(set)
    for address, name, _ in wanted: spoken[address].add(name)
    for address, (_, quoted) in loose.items(): spoken[address] |= quoted
    sites, failures, unnamed = {}, [], []
    for address, (source, _) in sorted(loose.items()):
        if address in starts: continue
        where = '%s: 0x%X' % (source, address)
        returned = binary.branch(address - 5) if binary.entry(address - 5) is not None else (None, None)
        here = binary.branch(address) if binary.entry(address) is not None else (None, None)
        returned = returned if returned[0] == 0xE8 and returned[1] in starts else None
        here = here if here[1] in starts else None
        if not returned and not here: unnamed.append(where); continue
        if returned and here: failures.append('both a call and the return of one ' + where); continue
        instruction = address - 5 if returned else address
        opcode, target = returned or here
        root = binary.root(binary.entry(instruction))
        container = binary.functions[root][0] if root is not None else None
        if container not in starts: failures.append('not inside a declared method ' + where); continue
        if binary.branches(container, opcode, target) != [instruction]:
            failures.append('not the only such branch of its method ' + where); continue
        inside, reached = one(container), one(target)
        if not inside or not reached: failures.append('undeclarable ' + where); continue
        sites[instruction] = '    {0x%X, 0x%02X, %s, %s},' % (instruction, opcode, inside, reached)

    # What no declaration resolves: the shared body of a generic method the sources use by
    # its address alone, and a function start without any declaration. Each is the only
    # callee its declared callers share.
    plain = {int(line.split(',', 1)[0].strip(' {'), 16) for line in lines if line.rstrip(',').split(', ')[7] == 'false'}
    floor = min(plain)
    callees = {}
    def callee(address, callers, where, more=()):
        usable = lambda c: c in starts and one(c) and one(c).split(', ')[7] == 'false' and binary.callees(c)[address] == 1
        callers = [c for c in callers if usable(c)][:CALLERS]
        # As few callers as tell it apart: others are added while several callees remain.
        for extra in more:
            if len(callers) >= CALLERS or (len(callers) > 1 and common(binary, callers, floor) == [address]): break
            if extra not in callers and usable(extra) and len(common(binary, callers + [extra], floor)) < len(common(binary, callers, floor)):
                callers.append(extra)
        found = common(binary, callers, floor) if len(callers) > 1 else None
        if found != [address]: failures.append('not the only callee its callers share (%s) %s' % (found, where)); return
        callees[address] = '    {0x%X, 0x%X, %d, {%s}},' % (address, binary.size(address), len(callers), ', '.join(one(c) for c in callers))
    for address, (source, _) in sorted(loose.items()):
        if address in starts and address not in plain:
            reaching = [int(sites[k].split('{')[2].split(',')[0], 16) for k in sorted(sites) if sites[k].split('}, {')[1].startswith('0x%X, ' % address)]
            if not reaching: continue    # reached through a method of an instantiated class only (Native)
            callee(address, sorted(set(reaching)), '%s: 0x%X' % (source, address), binary.callers(address))
    stillUnnamed = []
    for where in unnamed:
        address = int(where.rsplit(' ', 1)[1], 16)
        if address < floor or not binary.size(address): stillUnnamed.append(where); continue
        callee(address, binary.callers(address), where)
    unnamed = stillUnnamed
    counts['callees'] = len(callees)

    # The runtime's initialization counter and lock, and the heap counters' exports.
    waiting = (ROOT / 'src/core/runtime.cpp').read_text(encoding='utf-8')
    waiting = waiting[waiting.index('void Api::WaitForInitialization'):]
    init = int(re.search(r'NativeAt\((0x[0-9A-Fa-f]+)\)', waiting)[1], 16)
    initCount = int(re.search(r'count = [^;]*: (0x[0-9A-Fa-f]+)\)\)', waiting)[1], 16)
    initLock = int(re.search(r'lock = [^;]*: (0x[0-9A-Fa-f]+)\)\)', waiting)[1], 16)
    heap = re.search(r'GcUsedExport = (0x[0-9A-Fa-f]+), GcHeapExport = (0x[0-9A-Fa-f]+);',
                     (ROOT / 'src/ui/perf-overlay.cpp').read_text(encoding='utf-8'))
    gcUsed, gcHeap = int(heap[1], 16), int(heap[2], 16)
    if binary.exports.get('il2cpp_gc_get_used_size') != gcUsed or binary.exports.get('il2cpp_gc_get_heap_size') != gcHeap:
        failures.append('heap counter exports are elsewhere')
    if probe(binary) != (init, initCount, initLock):
        failures.append('initialization probe finds %s, the sources wait on %s' % (probe(binary), (init, initCount, initLock)))
    for where in unnamed: print('unnamed', where)
    counts['unnamed'] = len(unnamed); counts['sites'] = len(sites)
    fieldLines = set()
    for (form, owner, field, offset), sources in sorted(named.items()):
        source = Path(sources[0]).name
        assembly, _, type_ = owner.rpartition(':')
        rows = [r for r in byField[(type_, field)] if not assembly or r['assembly'] == assembly]
        where = '%s: %s("%s", "%s", 0x%X)' % (source, form, owner, field, offset)
        if len(rows) != 1: failures.append(('no such field ' if not rows else 'type declared by several assemblies ') + where); continue
        row = rows[0]
        if row.get('flags', 0) & 0x10: failures.append('static field ' + where); continue
        if form == 'GenericFieldAt':
            if '`' not in type_: failures.append('not a generic type ' + where)
            counts['generic fields'] += 1; continue
        if '`' in type_: failures.append('generic type, use GenericFieldAt ' + where); continue
        stated = int(row['address']['Offset'], 16)
        if stated != offset + (0x10 if form == 'UnboxedFieldAt' else 0): failures.append('declared at 0x%X ' % stated + where); continue
        space, chain = declared(row['assembly'], type_, types)
        parts = [literal(row['assembly']), literal(space), literal(chain), literal(field), literal(owner),
                 literal(simple(row['signature'])), literal(','.join(sorted(set(sources))))]
        if None in parts: counts['not ascii'] += 1; continue
        fieldLines.add('    {%s, %s, %s, %s, 0x%X, %s, %s, %s},' % (*parts[:4], stated, *parts[4:]))
    # On a client other than the pinned one, a field the game no longer declares disables
    # the features whose sources read it (InstallFeature's list in core/module.cpp): every
    # such source must belong to one, or be the module's own (a refusal of the whole client).
    worker = (ROOT / 'src/core/module.cpp').read_text(encoding='utf-8')
    prefixes = {q for m in re.finditer(r'InstallFeature\("[^"]+", \{([^}]*)\}', worker) for q in QUOTED.findall(m[1])}
    for sources in named.values():
        for source in sources:
            if source != 'core/module.cpp' and not any(source.startswith(prefix) for prefix in prefixes):
                failures.append('no feature of core/module.cpp lists %s, which reads a field by offset' % source)
    if failures: sys.exit('\n'.join(sorted(set(failures))))
    counts['fields'] = len(fieldLines)
    text = ('#pragma once\n#include <cstddef>\n#include <cstdint>\n'
            '// Generated by tools/generate-contracts.py from the declarations of the pinned\n'
            '// client: do not edit. One line per managed declaration of a guarded method the\n'
            '// sources name; `signature` is Return(Parameters) in run-time class names.\n'
            '// `size`: the length of the first part of its body in the function table, 0 for a\n'
            '// leaf without an entry there.\n'
            'struct MethodContract {\n    uintptr_t rva; const char* image; const char* space; const char* type; const char* name;\n'
            '    int argc; const char* signature; bool generic; bool isStatic; uint32_t size;\n};\n'
            'inline constexpr MethodContract MethodContracts[] = {\n' + '\n'.join(lines) + '\n};\n'
            '// One line per instance field the sources read by offset: the offset from the\n'
            '// object, as il2cpp_field_get_offset gives it (an unboxed value starts 0x10 later).\n'
            '// `owner`: the type as the sources spell it; `fieldType`: its run-time class name;\n'
            '// `sources`: the files that read it.\n'
            'struct FieldContract {\n    const char* image; const char* space; const char* type; const char* name; size_t offset;\n'
            '    const char* owner; const char* fieldType; const char* sources;\n};\n'
            'inline constexpr FieldContract FieldContracts[] = {\n' + '\n'.join(sorted(fieldLines)) +
            '\n    {nullptr, nullptr, nullptr, nullptr, 0, nullptr, nullptr, nullptr}, // end mark: the array is never empty\n};\n'
            '// One line per address the sources name inside a method: a direct call (0xE8) or\n'
            '// jump (0xE9) of the method `inside`, the only one it has to the method `reached`.\n'
            'struct SiteContract { uintptr_t rva; unsigned char opcode; MethodContract inside; MethodContract reached; };\n'
            'inline constexpr SiteContract SiteContracts[] = {\n' + '\n'.join(sites[k] for k in sorted(sites)) + '\n};\n'
            '// One line per address that has no declaration of its own (a function the declarations\n'
            '// do not name, the shared body of a generic method): the only function at or above the\n'
            '// lowest declared method that each of `callers` calls exactly once.\n'
            'struct CalleeContract { uintptr_t rva; uint32_t size; unsigned count; MethodContract callers[%d]; };\n'
            'inline constexpr CalleeContract CalleeContracts[] = {\n' % CALLERS + '\n'.join(callees[k] for k in sorted(callees)) + '\n};\n'
            '// What Api::WaitForInitialization waits on (the runtime\'s initialization function,\n'
            '// its counter and its lock) and the heap counters\' exports of the overlay.\n'
            'inline constexpr uintptr_t InitRva = 0x%X, InitCountRva = 0x%X, InitLockRva = 0x%X, GcUsedRva = 0x%X, GcHeapRva = 0x%X;\n'
            % (init, initCount, initLock, gcUsed, gcHeap))
    print(json.dumps(counts))
    if args.check:
        if OUTPUT.read_text(encoding='utf-8') != text: sys.exit('contracts.hpp is not the generated file')
        print('contracts.hpp is up to date')
    else:
        OUTPUT.write_text(text, encoding='utf-8', newline='\n')


main()

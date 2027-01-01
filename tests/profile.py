"""Names and counts the functions in a .samples file of the test runner (its command "profile").

python profile.py RESULT.samples --game functions.tsv [--map NAME.asi=NAME.map ...] [--top 40]

--game  Table with the functions of the exe: address, size, name, and where a jump leads (tab separated, hex)
--map   Linker map of a mod, for example MixSets.asi=MixSets.map. More than one is possible
"""
import argparse, bisect, collections, re, struct


class Functions:
    """Sorted start addresses with names"""

    def __init__(self, entries):
        entries.sort()
        self.starts = [e[0] for e in entries]
        self.names = [e[1] for e in entries]

    def find(self, address):
        i = bisect.bisect_right(self.starts, address) - 1
        return self.names[i] if i >= 0 else None


def read_game(path):
    entries = []
    for line in open(path, encoding='utf-8', errors='replace'):
        columns = line.rstrip('\n').split('\t')
        try:
            address = int(columns[0], 16)
        except ValueError:
            continue
        entries.append((address, columns[2]))
        # The function itself is somewhere else, and has the better name here
        if len(columns) > 3 and columns[3]:
            try:
                entries.append((int(columns[3], 16), columns[2]))
            except ValueError:
                pass
    best = {}
    for address, name in entries:
        if address not in best or 'FUN_' in best[address] or 'thunk' in best[address]:
            best[address] = name
    return Functions(list(best.items()))


def readable(symbol):
    """?Setup@ProcObjects@@SAXXZ -> ProcObjects::Setup"""
    match = re.match(r'\?+([\w$]+)@([^@]*(?:@[^@]+)*?)@@', symbol)
    if not match:
        return symbol
    scopes = [s for s in match.group(2).split('@') if s and not s.startswith('?A0x')]
    return '::'.join(reversed([match.group(1)] + scopes))


def read_map(path):
    entries = []
    for line in open(path, encoding='latin-1'):
        match = re.match(r'\s*0001:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{8})\s+(?:f|i|\s)', line)
        if match:
            entries.append((int(match.group(2), 16) - 0x10000000, readable(match.group(1))))
    return Functions(entries)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('samples')
    parser.add_argument('--game', required=True)
    parser.add_argument('--map', action='append', default=[])
    parser.add_argument('--top', type=int, default=40)
    parser.add_argument('--frame', type=float, help='milliseconds of a frame, to show times instead of percent')
    options = parser.parse_args()

    data = open(options.samples, 'rb').read()
    count, = struct.unpack_from('<I', data)
    modules, at = [], 4
    for _ in range(count):
        base, size = struct.unpack_from('<II', data, at)
        modules.append((base, size, data[at + 8:at + 64].split(b'\0')[0].decode('latin-1')))
        at += 64
    modules.sort()
    bases = [m[0] for m in modules]
    game = read_game(options.game)
    maps = {}
    for entry in options.map:
        name, path = entry.split('=', 1)
        maps[name.lower()] = read_map(path)

    def locate(address):
        """Module and function"""
        i = bisect.bisect_right(bases, address) - 1
        if i < 0 or address >= modules[i][0] + modules[i][1]:
            return 'code without a file', 'code without a file'
        base, _, name = modules[i]
        if name.lower() == 'gta_sa.exe':
            return name, game.find(address) or hex(address)
        if name.lower() in maps:
            return name, maps[name.lower()].find(address - base) or hex(address - base)
        return name, f'{name}+{(address - base) & ~0xFFF:X}'

    cache = {}
    def cached(address):
        if address not in cache:
            cache[address] = locate(address)
        return cache[address]

    total = 0
    own, inside, own_module, inside_module = (collections.Counter() for _ in range(4))
    callers = collections.defaultdict(collections.Counter)
    while at < len(data):
        n, = struct.unpack_from('<I', data, at)
        addresses = struct.unpack_from(f'<{n}I', data, at + 4)
        at += 4 + 4 * n
        total += 1
        places = [cached(a) for a in addresses]
        own[places[0]] += 1
        own_module[places[0][0]] += 1
        for place in set(places):
            inside[place] += 1
        for module in {p[0] for p in places}:
            inside_module[module] += 1
        for caller in places[1:]:
            if caller[0] != places[0][0]:
                callers[places[0][0]][caller] += 1
                break

    def part(number):
        share = number / max(total, 1)
        return f'{share * options.frame:7.3f} ms' if options.frame else f'{share * 100:6.2f} %'

    print(f'{total} samples. "own" is the function itself, "with calls" also counts what it called (a bit too much, the stack is only searched)\n')
    print('MODULES                                 own     with calls')
    for module, number in own_module.most_common(25):
        print(f'{module[:32]:32} {part(number)}  {part(inside_module[module])}')
    for title, counter in (('FUNCTIONS, own time', own), ('FUNCTIONS, with what they called', inside)):
        print(f'\n{title}')
        for (module, name), number in counter.most_common(options.top):
            print(f'{part(number)}  {module[:20]:20} {name[:90]}')
    print('\nWHO CALLS OTHER MODULES')
    for module, _ in own_module.most_common(6):
        print(module, ', '.join(f'{name[:50]} {part(number).strip()}' for (_, name), number in callers[module].most_common(8)))


main()

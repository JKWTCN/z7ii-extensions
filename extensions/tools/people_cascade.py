"""Convert the pinned MIT-licensed Pico v6 facefinder into a private build header."""
import hashlib
from pathlib import Path
import struct

# nenadmarkus/pico @ 6ed0feb156a66965b0383fa0e1f5cf2573239567, core/facefinder
SHA256 = '280b47a50201ab7c62d7efd4203d69d36e4a62c108bf8b702b11a7e8e2f2fae1'
TREE = struct.Struct('<252b64b64hi')


def write_header(model: Path, output: Path):
    data = model.read_bytes()
    if hashlib.sha256(data).hexdigest() != SHA256:
        raise ValueError('Expected the pinned Pico v6 core/facefinder (see tools/portrait_ridge)')
    version, _, depth, count, scale, bits = struct.unpack_from('<6i', data)
    if (version, depth, count, scale, bits) != (6, 6, 468, 4096, 16) or len(data) != 24 + count * TREE.size:
        raise ValueError('Incompatible facefinder layout')

    def row(values):
        return '{' + ','.join(map(str, values)) + '}'

    with output.open('w', encoding='ascii') as stream:
        stream.write('/* Pico v6, Copyright (c) 2013 Nenad Markus, MIT */\n')
        stream.write('static const struct search_tree search_trees[SEARCH_TREES] = {\n')
        for tree in TREE.iter_unpack(data[24:]):
            nodes = row(row(tree[i:i+4]) for i in range(0, 252, 4))
            stream.write(row([nodes, row(tree[252:316]), row(tree[316:380]), tree[-1]]) + ',\n')
        stream.write('};\n')

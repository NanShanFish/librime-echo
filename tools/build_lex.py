"""Rebuild the public ELX1 from Wanxiang's tiger-fuzhu release and R2 EV01.

Python 3.11+ standard library. No network, Rime installation or user data.
"""
import argparse
from collections import Counter, defaultdict
from functools import lru_cache
from hashlib import file_digest
from math import log
from pathlib import Path
import re
from struct import Struct, pack, unpack
from unicodedata import normalize
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
EDGE = Struct('>Qd4H')
FINAL = dict(iu='q', ei='w', uan='r', ue='t', ve='t', un='y', uo='o', ie='p', ong='s',
             iong='s', ai='d', en='f', eng='g', ang='h', an='j', ing='k', uai='k', iang='l',
             uang='l', ou='z', ia='x', ua='x', ao='c', ui='v', iao='n', ian='m', **{'in': 'b'})
INITIAL = {'zh': 'v', 'ch': 'i', 'sh': 'u'}


def verify(path, manifest, name):
    files = {filename: sha for sha, filename in (line.split() for line in manifest.read_text().splitlines())}
    with path.open('rb') as f:
        if file_digest(f, 'sha256').hexdigest() != files[name]:
            raise ValueError(f'Expected the pinned {name}')


def alphabet(path):
    verify(path, ROOT / 'assets.sha256', 'vectors.bin')
    with path.open('rb') as f:
        magic, n = unpack('>4sI', f.read(8))
        if magic != b'EV01' or n != 5510:
            raise ValueError('Expected R2 vectors')
        f.seek((50 + 3) * 768 * 4, 1)  # positions, CLS, SEP, MASK
        return {chr(unpack('>I', f.read(8 + 768 * 4)[:4])[0]) for _ in range(n)}


@lru_cache(maxsize=4096)
def xiaohe(spelling):
    raw = normalize('NFD', spelling).replace('u\u0308', 'v')
    s = re.sub('[\u0300\u0301\u0304\u030c]', '', raw)
    if not re.fullmatch('[a-z]+', s):
        return ''
    if s in ('n', 'ng', 'm'):
        return {'n': 'en', 'ng': 'ng', 'm': 'me'}[s]
    if s[0] in 'aoe':
        if s in ('a', 'o', 'e'):
            return s * 2
        if s in ('ai', 'ao', 'ei', 'er', 'an', 'en', 'ou'):
            return s
        return s[0] + FINAL[s] if s in ('ang', 'eng') else ''
    initial = s[:2] if s[:2] in INITIAL else s[0]
    tail = s[len(initial):]
    if initial not in INITIAL and initial not in 'bpmfdtnlgkhjqxrzcswy':
        return ''
    if tail not in FINAL and tail not in ('a', 'e', 'i', 'o', 'u', 'v'):
        return ''
    return INITIAL.get(initial, initial) + FINAL.get(tail, tail)


def entries(archive, name):
    with archive.open(f'dicts/{name}.pro.dict.yaml') as f:
        for raw in f:
            if raw.strip() == b'...':
                break
        for raw in f:
            if raw.startswith(b'#') or not raw.strip():
                continue
            fields = raw.decode('utf-8').rstrip().split('\t')
            if len(fields) not in (2, 3) or (len(fields) == 3 and not fields[2].isdecimal()):
                continue  # Skip malformed rows (e.g. a non-numeric '10s' weight).
            yield fields[0], fields[1], max(1, int(fields[2])) if len(fields) == 3 else 1


def collect(archive, chars):
    sound, shapes = defaultdict(Counter), defaultdict(Counter)
    for c, entry, freq in entries(archive, 'zi'):
        if c not in chars:
            continue
        spelling, _, shape = entry.partition(';')
        code = xiaohe(spelling)
        if code:
            sound[code][c] = max(sound[code][c], freq)
        if re.fullmatch('[a-z]{2}', shape):
            shapes[shape][c] = max(shapes[shape][c], freq)
    for table in (sound, shapes):
        if set().union(*table.values()) != chars:
            raise ValueError('Missing reading or auxiliary code')
    edges = {(code, c): freq for code, row in sound.items() for c, freq in row.items()}
    # The public weights are raw frequencies, not the old scaled dictionary scores.
    for source in ('jichu', 'duoyin'):
        for word, entry, freq in entries(archive, source):
            if not 2 <= len(word) <= 4:
                continue
            if source == 'jichu' and freq < (200 if len(word) == 2 else 1000):
                continue
            codes = [xiaohe(part.partition(';')[0]) for part in entry.split()]
            if len(codes) != len(word) or any(c not in sound.get(k, ()) for c, k in zip(word, codes)):
                continue
            key = (''.join(codes), word)
            edges[key] = max(edges.get(key, 0), freq)
    if len(edges) > 500000:
        raise ValueError('ELX1 edge limit exceeded')
    return sound, shapes, edges


def key(code):
    value = 0
    for c in code:
        value = (value << 5) + ord(c) - 96
    return value


def table(out, rows):
    out.write(pack('>I', len(rows)))
    slots = {}
    for code, row in sorted(rows.items()):
        chars = sorted(row, key=lambda c: (-row[c], c))
        out.write(pack('>H', len(code)) + code.encode('ascii'))
        out.write(pack(f'>H{len(chars)}I', len(chars), *map(ord, chars)))
        slots[code] = {c: i for i, c in enumerate(chars)}
    return slots


def export(archive, vectors, dest):
    verify(archive, ROOT / 'tools/wanxiang.sha256', 'rime-wanxiang-tiger-fuzhu.zip')
    chars = alphabet(vectors)
    with ZipFile(archive) as z:
        sound, shapes, edges = collect(z, chars)
    total = sum(edges.values())
    with dest.open('xb') as out:
        out.write(b'ELX1')
        slots = table(out, sound)
        table(out, shapes)
        out.write(pack('>I', len(edges)))
        for code, word in sorted(edges, key=lambda item: (key(item[0]), item[1])):
            indices = [slots[code[2*i:2*i+2]][c] for i, c in enumerate(word)]
            logp = round(log(edges[code, word] / total), 9)
            out.write(EDGE.pack(key(code), logp, *indices, *([0] * (4 - len(word)))))
    print(f'{len(chars)} characters, {len(sound)} sound codes, {len(shapes)} auxiliary codes, {len(edges)} edges')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('archive', type=Path)
    parser.add_argument('vectors', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    export(args.archive, args.vectors, args.output)

"""export_products.py -- DEV ONLY: dump soundbao_v2's products/layers/audio statuses to one binary
file, so the C++ build stage can be validated byte-exact against the deployed forges before the
C++ audio stage exists. Not needed (and not usable) by end users.

Format (little-endian): repeated records
  u8 tag | key: u8 forge(0 dlcworld,1 lod) | str bundle | str res | u16 occ | u16 j | fields...
where str = u16 len + bytes, blob = u32 len + bytes (len 0xffffffff = None).
  tag 'P' product: str kind | blob rec | u32 comp_cid(+1, 0=None) | blob comp | str entry_lang |
                   u32 entry_cid | blob entry | u32 newcomp_cid(+1) | blob newcomp |
                   u32 add_retail_comp(+1) | u8 sub5child | str how
  tag 'A' audio rec: str verdict | str status | str lang(None='')
  tag 'L' layer: u32 id | blob pcrec | blob container
usage: python export_products.py <pop2k8_tools dir> <out file>
"""
import os, sys, pickle, struct

tools, dst = sys.argv[1], sys.argv[2]
OUT = os.path.join(tools, 'soundbao_v2', 'out')
prod = pickle.load(open(os.path.join(OUT, 'products.pkl'), 'rb'))
recs = pickle.load(open(os.path.join(OUT, 'audio.pkl'), 'rb'))
layers = pickle.load(open(os.path.join(OUT, 'layers.pkl'), 'rb'))
FORGE = {'dataps3_dlcworld.forge': 0, 'dataps3_lod_dlc.forge': 1}
out = bytearray()
def s(x): b = (x or '').encode('latin1'); return struct.pack('<H', len(b)) + b
def b(x): return struct.pack('<I', 0xffffffff) if x is None else struct.pack('<I', len(x)) + bytes(x)
def key(k):
    fn, bn, rn, oc, j = k
    return bytes([FORGE[fn]]) + s(bn) + s(rn) + struct.pack('<HH', oc, j)
for k, p in prod.items():
    out += b'P' + key(k) + s(p['kind']) + b(p.get('rec'))
    c = p.get('comp')
    out += struct.pack('<I', 0 if c is None else c[0] + 1) + b(None if c is None else c[1])
    e = p.get('entry')
    out += s(None if e is None else e[0]) + struct.pack('<I', 0 if e is None else e[1]) + b(None if e is None else e[2])
    n = p.get('newcomp')
    out += struct.pack('<I', 0 if n is None else n[0] + 1) + b(None if n is None else n[1])
    a = p.get('add_retail_comp')
    out += struct.pack('<I', 0 if a is None else a + 1) + bytes([1 if p.get('sub5child') else 0]) + s(p.get('how'))
for r in recs:
    out += b'A' + key(r['key']) + s(r['verdict']) + s(r['status']) + s(r['lang'])
for i, (rec, cont) in layers.items():
    out += b'L' + struct.pack('<I', i) + b(rec) + b(cont)
open(dst, 'wb').write(out)
print('wrote', dst, len(out), 'bytes;', len(prod), 'products', len(recs), 'audio recs', len(layers), 'layers')

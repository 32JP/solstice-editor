"""Generates src/core/object_names.inc from the disassembly's bank_val.inc (con_obj_id_* constants).

usage: python gen_object_names.py <bank_val.inc> <out.inc>

An object ID is placeable in the editor when bank_val.inc
  - defines it (not commented out) with a description, or
  - has it commented out but marked "unused" (those work and may be used as-is).
Commented-out IDs without a description crash the game or glitch, so they cannot be placed.
"""
import re
import sys

src, dst = sys.argv[1], sys.argv[2]
names = {}
placeable = set()
pattern = re.compile(r'\s*(;?)\s*con_obj_id_(\w+)\s*=\s*\$([0-9A-Fa-f]{2})\s*;?\s*(.*)')
with open(src, encoding='utf-8', errors='replace') as f:
    for line in f:
        m = pattern.match(line)
        if not m:
            continue
        commented, name, value, desc = m.group(1) == ';', m.group(2), int(m.group(3), 16), m.group(4).strip()
        if value not in names or (desc and not names[value]):
            names[value] = desc
        if desc and (not commented or 'unused' in desc.lower()):
            placeable.add(value)
        elif not commented and value >= 0x80:
            placeable.add(value)  # named item constants (e.g. con_obj_id_hat_00) always have text

out = ['// Generated from bank_val.inc (con_obj_id_*) by tools/gen_object_names.py - do not edit.',
       'static const char* const kObjectNames[256] = {']
for i in range(256):
    text = names.get(i, '').replace('\\', '\\\\').replace('"', '\\"')
    out.append(f'    "{text}",  // ${i:02X}')
out.append('};')
out.append('static const bool kObjectPlaceable[256] = {')
row = []
for i in range(256):
    row.append('true' if i in placeable else 'false')
    if len(row) == 16:
        out.append('    ' + ', '.join(row) + ',')
        row = []
out.append('};')
with open(dst, 'w', newline='\n', encoding='utf-8') as f:
    f.write('\n'.join(out) + '\n')
print(f'{len(names)} object IDs named, {len(placeable)} placeable')

#!/usr/bin/env python3
"""Writes the web guide's page (platform/3ds/romfs/web) as a C file, for the consoles without a romfs
(the PS Vita and the Wii U: platform/pc/source/web_guide_pc.c).

    embed_pages.py OUT.c FILE [FILE ...]
"""
import os
import sys

out, files = sys.argv[1], sys.argv[2:]
text = ["/* Written by tools/web-guide/embed_pages.py. */",
        "typedef struct { const char* name; const unsigned char* data; unsigned size; } WebGuideFile;"]
rows = []
for i, path in enumerate(files):
    with open(path, "rb") as f:
        data = f.read()
    text.append(f"static const unsigned char kFile{i}[] = {{")
    text += [",".join(map(str, data[at:at + 32])) + "," for at in range(0, len(data), 32)]
    text.append("};")
    rows.append(f'    {{ "{os.path.basename(path)}", kFile{i}, {len(data)} }},')
text += ["const WebGuideFile gWebGuideFiles[] = {", *rows, "};",
         f"const unsigned gWebGuideFileCount = {len(files)};", ""]
with open(out, "w", newline="\n") as f:
    f.write("\n".join(text))

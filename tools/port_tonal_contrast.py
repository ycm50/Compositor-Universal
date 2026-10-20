"""Copy `adjust_tonal_contrast` and the helpers it calls into this build's AdjustPixels.c.

The function is a plain loop over the pixels, so it needs no de-blocking; it does need
`camera_clamp`, `rec709`, `write_premultiplied` and `tonal_smooth`, which the partial copy in this
build did not carry.
"""
import re

SOURCE = r"A:\Downloads\Compositor\Compositor\Rendering\AdjustPixels.c"
TARGET = r"A:\Downloads\Compositor\universal\core\kernels\AdjustPixels.c"

WANTED = [
    "static double camera_clamp(",
    "static double rec709(",
    "static void write_premultiplied(",
    "static double tonal_smooth(",
    "void adjust_tonal_contrast(",
]

with open(SOURCE, "r", encoding="utf-8", newline="") as handle:
    raw = handle.read()
newline = "\r\n" if "\r\n" in raw else "\n"
lines = raw.replace("\r\n", "\n").split("\n")

with open(TARGET, "r", encoding="utf-8", newline="") as handle:
    existing = handle.read().replace("\r\n", "\n")

pieces = []
for needle in WANTED:
    if needle.replace("static ", "") in existing and needle in existing:
        continue  # already there
    start = None
    for index, line in enumerate(lines):
        if line.startswith(needle):
            start = index
            break
    if start is None:
        raise SystemExit("missing: " + needle)
    end = start
    while lines[end] != "}":
        end += 1
    # Include the comment block directly above, if there is one.
    first = start
    while first > 0 and lines[first - 1].startswith("//"):
        first -= 1
    pieces.append("\n".join(lines[first : end + 1]))

block = "\n\n".join(pieces)
# Add it before the C++ linkage guard's closing `}` at the very end of the file.
marker = "#ifdef __cplusplus\n}\n#endif"
if marker in existing:
    out = existing.replace(marker, block + "\n\n" + marker, 1)
else:
    out = existing.rstrip("\n") + "\n\n" + block + "\n"
if newline == "\r\n":
    out = out.replace("\n", "\r\n")
with open(TARGET, "w", encoding="utf-8", newline="") as handle:
    handle.write(out)
print("added", len(pieces), "function(s) to", TARGET)

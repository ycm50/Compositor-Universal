"""Port DitherPixels.c: its block-parallel bands become nested loops.

`in_bands(count, ^(start, end) { BODY });` only reads the enclosing function's variables, so the
body can be moved into a nested loop that declares `start` and `end` itself — no context structs.
The bands are cut with the same arithmetic as the original, one after another, so the pixels come
out the same.
"""
SOURCE = r"A:\Downloads\Compositor\Compositor\Rendering\DitherPixels.c"
TARGET = r"A:\Downloads\Compositor\universal\core\kernels\DitherPixels.c"

HEADER_COMMENT = (
    "// Runs the band body over `count` items split into a few runs, one after another. The runs\n"
    "// are cut exactly as the original's concurrent run cut them."
)

with open(SOURCE, "r", encoding="utf-8", newline="") as handle:
    raw = handle.read()
newline = "\r\n" if "\r\n" in raw else "\n"
lines = raw.replace("\r\n", "\n").split("\n")

lines = [line for line in lines if "dispatch/dispatch.h" not in line]

# 1. The band runner itself goes away: the loops below replace it.
runner = None
for index, line in enumerate(lines):
    if line.startswith("static void in_bands("):
        runner = index
        break
if runner is None:
    raise SystemExit("no in_bands")
end = runner
while lines[end] != "}":
    end += 1
lines[runner : end + 1] = []

# 2. Every call becomes a nested loop. Sites are found from the end so indices stay valid.
sites = []
for index, line in enumerate(lines):
    if "in_bands(" in line and "^(size_t" in line:
        after_comma = line.split("in_bands(", 1)[1]
        count_expr = after_comma.split(",", 1)[0].strip()
        names = after_comma.split("^(", 1)[1].split(")", 1)[0]
        first_name, last_name = [part.strip().split()[-1] for part in names.split(",")]
        sites.append((index, count_expr, first_name, last_name))

if not sites:
    raise SystemExit("no call sites")

for index, count_expr, first_name, last_name in reversed(sites):
    indent = lines[index][: len(lines[index]) - len(lines[index].lstrip())]
    # Find the matching `});` for this block.
    stop = index + 1
    while lines[stop].strip() != "});":
        stop += 1
    body = lines[index + 1 : stop]

    inner = indent + "    "
    replacement = [
        indent + "{",
        inner + "size_t bands_ = " + count_expr + " < 64 ? 1 : 32;",
        inner + "size_t size_ = (" + count_expr + " + bands_ - 1) / bands_;",
        inner + "for (size_t band_ = 0; band_ < bands_; ++band_) {",
        inner + "    size_t " + first_name + " = band_ * size_;",
        inner + "    size_t " + last_name + " = " + first_name + " + size_ < " + count_expr
        + " ? " + first_name + " + size_ : " + count_expr + ";",
        inner + "    if (" + first_name + " >= " + last_name + ") continue;",
    ]
    # The body keeps its own indentation, one level deeper.
    for line in body:
        replacement.append(("    " + line) if line.strip() else line)
    replacement.append(inner + "}")
    replacement.append(indent + "}")
    lines[index : stop + 1] = replacement

# 3. Say what replaced the helper, where it used to be, if anything mentioned it.
out = "\n".join(lines)
if newline == "\r\n":
    out = out.replace("\n", "\r\n")
with open(TARGET, "w", encoding="utf-8", newline="") as handle:
    handle.write(out)
print("rewrote", TARGET, len(out.splitlines()), "lines,", len(sites), "sites")

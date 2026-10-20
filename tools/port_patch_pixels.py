"""Port PatchPixels.c with its three block-parallel loops turned into serial band functions.

Reads the original from the Swift project (never hand-edited), and writes the port. The bands
are cut exactly as `in_row_bands` cut them, and a band only reads another through the `before`
snapshot, so running them one after another gives the same pixels as running them all at once.
"""
SOURCE = r"A:\Downloads\Compositor\Compositor\Rendering\PatchPixels.c"
TARGET = r"A:\Downloads\Compositor\universal\core\kernels\PatchPixels.c"

with open(SOURCE, "r", encoding="utf-8", newline="") as handle:
    raw = handle.read()
newline = "\r\n" if "\r\n" in raw else "\n"
lines = raw.replace("\r\n", "\n").split("\n")


def find(needle, start=0):
    for index in range(start, len(lines)):
        if lines[index].startswith(needle):
            return index
    raise SystemExit("missing: " + needle)


def close_brace(start):
    for index in range(start + 1, len(lines)):
        if lines[index] == "}":
            return index
    raise SystemExit("unterminated function at %d" % start)


def body_of(start, end):
    """The lines inside the `in_row_bands(...)` block of a function."""
    for index in range(start, end):
        if "in_row_bands(" in lines[index]:
            for stop in range(index + 1, end):
                if lines[stop].strip() == "});":
                    return lines[index + 1 : stop]
    raise SystemExit("no block in function at %d" % start)


# 1. No libdispatch in this build.
lines = [line for line in lines if "dispatch/dispatch.h" not in line]

# 2. The runner keeps the same band arithmetic, one band after another.
runner_start = find("static void in_row_bands(")
runner_end = close_brace(runner_start)
lines[runner_start : runner_end + 1] = """\
// Runs `body` over rows split into bands, one after another. The bands are cut exactly as the
// original's concurrent run cut them, and a band only reads another through the `before`
// snapshot, so the result is the same pixel for pixel.
typedef void (*BandBody)(void *context, int band, int start, int end);

static void in_row_bands(int rows, BandBody body, void *context) {
    int bands = rows < 32 ? 1 : 16, size = (rows + bands - 1) / bands;
    for (int band = 0; band < bands; ++band) {
        int start = band * size, end = start + size < rows ? start + size : rows;
        if (start < end) body(context, band, start, end);
    }
}""".split("\n")

SITES = [
    {
        "signature": "static void patchmatch_pass(Level *L, int forward, uint32_t seed, const int *before) {",
        "struct": "typedef struct { Level *level; int forward; uint32_t seed; const int *before; } PatchmatchContext;",
        "band": "patchmatch_band",
        "locals": [
            "    Level *L = c->level;",
            "    int forward = c->forward;",
            "    uint32_t seed = c->seed;",
            "    const int *before = c->before;",
            "    int w = L->w, h = L->h, step = forward ? 1 : -1, reach = w > h ? w : h;",
        ],
        "driver": [
            "static void patchmatch_pass(Level *L, int forward, uint32_t seed, const int *before) {",
            "    PatchmatchContext context = { L, forward, seed, before };",
            "    in_row_bands(L->h, patchmatch_band, &context);",
            "}",
        ],
    },
    {
        "signature": "static void vote(Level *L, float sharpness) {",
        "struct": "typedef struct { Level *level; float spread; } VoteContext;",
        "band": "vote_band",
        "locals": [
            "    Level *L = c->level;",
            "    float spread = c->spread;",
            "    int w = L->w, h = L->h;",
        ],
        "driver": [
            "static void vote(Level *L, float sharpness) {",
            "    int w = L->w, h = L->h;",
            "    double total = 0;",
            "    long count = 0;",
            "    for (int p = 0; p < w * h; ++p) if (L->target[p] && L->distance[p] < FLT_MAX) { total += L->distance[p]; ++count; }",
            "    float spread = (2.0f * (float)(count ? total / count : 1) + 1.0f) / sharpness;",
            "    VoteContext context = { L, spread };",
            "    in_row_bands(h, vote_band, &context);",
            "}",
        ],
    },
    {
        "signature": "static void measure(Level *L) {",
        "struct": "typedef struct { Level *level; } MeasureContext;",
        "band": "measure_band",
        "locals": [
            "    Level *L = c->level;",
            "    int w = L->w;",
        ],
        "driver": [
            "static void measure(Level *L) {",
            "    MeasureContext context = { L };",
            "    in_row_bands(L->h, measure_band, &context);",
            "}",
        ],
    },
]

for site in SITES:
    start = find(site["signature"])
    end = close_brace(start)
    body = body_of(start, end)
    replacement = ["", site["struct"], "",
                   "static void %s(void *context, int band, int start, int end) {" % site["band"],
                   "    %s *c = (%s *)context;" % (
                       site["struct"].split("} ")[1].rstrip(";"),
                       site["struct"].split("} ")[1].rstrip(";")),
                   "    (void)band;"]
    replacement += site["locals"]
    for line in body:
        replacement.append(line[4:] if line.startswith("    ") else line)
    replacement.append("}")
    replacement.append("")
    replacement += site["driver"]
    lines[start : end + 1] = replacement

out = "\n".join(lines)
if newline == "\r\n":
    out = out.replace("\n", "\r\n")
with open(TARGET, "w", encoding="utf-8", newline="") as handle:
    handle.write(out)
print("wrote", TARGET, len(out.splitlines()), "lines")

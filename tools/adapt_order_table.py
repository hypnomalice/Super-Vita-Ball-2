"""Restore only modified depth-bucket sentinels between original ordered passes."""
from pathlib import Path
import sys


def replace(text, old, new):
    if text.count(old) != 1:
        raise ValueError("Review order-table source boundary: " + old)
    return text.replace(old, new)


def adapt(text):
    marker = "void fn_1_CCB24(void)\n{"
    text = replace(text, marker, """/* Real callback nodes and their order are still owned by the game. */
static struct OrdTblNode *bucket_base;
static unsigned bucket_count, touched_count;
static u16 touched[0x4000];
static u32 touched_bits[0x4000 / 32];
static void mark_bucket(struct OrdTblNode *node)
{
    if (!bucket_base) return;
    unsigned long offset = (unsigned long)node - (unsigned long)bucket_base;
    if (offset >= bucket_count * sizeof(*node)) return;
    unsigned index = offset / sizeof(*node);
    u32 bit = 1u << (index % 32);
    if (!(touched_bits[index / 32] & bit)) {
        touched_bits[index / 32] |= bit;
        touched[touched_count++] = index;
    }
}
""" + marker)
    text = replace(text, "    g_ord_tbl_stuff->entries = buffer;",
                   "    smbita_order_disown();\n    g_ord_tbl_stuff->entries = buffer;")
    text = replace(text, "void fn_1_CCAA0(float", "static void smbita_order_disown(void);\n\nvoid fn_1_CCAA0(float")
    text = replace(text, marker, """static void smbita_order_disown(void)
{
    bucket_base = NULL;
    while (touched_count) touched_bits[touched[--touched_count] / 32] = 0;
}
""" + marker)
    orig = "    fn_1_CD29C(g_ord_tbl_stuff->entries, g_ord_tbl_stuff->maxEntries, 1);"
    text = replace(text, orig, """    if (bucket_base && bucket_base == g_ord_tbl_stuff->entries &&
        bucket_count == (unsigned)g_ord_tbl_stuff->maxEntries) {
        while (touched_count) {
            unsigned index = touched[--touched_count];
            bucket_base[index].next = index ? bucket_base + index - 1 : NULL;
            bucket_base[index].drawFunc = NULL;
            touched_bits[index / 32] = 0;
        }
        fn_1_CD398();
    } else {
        fn_1_CD29C(g_ord_tbl_stuff->entries, g_ord_tbl_stuff->maxEntries, 1);
        bucket_count = g_ord_tbl_stuff->maxEntries;
        bucket_base = bucket_count <= 0x4000 ? g_ord_tbl_stuff->entries : NULL;
    }""")
    # Accessors can return a bucket to callers that link nodes inline.
    if text.count("    return entry;") != 4:
        raise ValueError("Review order-table entry accessors")
    text = text.replace("    return entry;", "    mark_bucket(entry);\n    return entry;")
    text = replace(text, "            g_ord_tbl_stuff->lastEntry[-1].next = NULL;",
                   """        {
            mark_bucket(g_ord_tbl_stuff->lastEntry - 1);
            g_ord_tbl_stuff->lastEntry[-1].next = NULL;
        }""")
    text = replace(text, "    newNode->next = tblEntry->next;",
                   "    mark_bucket(tblEntry);\n    newNode->next = tblEntry->next;")
    # Re-read occupancy when the walk returns from a callback. Some producers
    # insert nodes while the table is being drawn.
    text = replace(text, "    while (node != NULL)\n    {", """    while (node != NULL)
    {
        unsigned long offset = (unsigned long)node - (unsigned long)bucket_base;
        if (bucket_base && offset < bucket_count * sizeof(*node)) {
            unsigned index = offset / sizeof(*node);
            unsigned word = index / 32;
            u32 bits = touched_bits[word] & (~0u >> (31u - index % 32));
            while (!bits && word) bits = touched_bits[--word];
            if (!bits) break;
            node = bucket_base + word * 32 + 31 - __builtin_clz(bits);
        }""")
    text = replace(text, "            node->drawFunc(node);", """#ifdef __vita__
            if (smbita_core0_audit) {
                const uint32_t callback = (uint32_t)((uintptr_t)node->drawFunc - (uintptr_t)fn_1_CD344);
                const uint64_t graph = smbita_graph_audit_begin();
                const int water = smbita_water_stream_sample();
                SmbitaWaterSource previous = smbita_water_stream_source;
                if (water) smbita_water_stream_source = (SmbitaWaterSource){NULL, callback};
                node->drawFunc(node);
                if (water) smbita_water_stream_source = previous;
                if (graph) smbita_graph_audit_end(callback, graph);
            } else
#endif
                node->drawFunc(node);""")
    return '#ifdef __vita__\n#include "vita_load_prof.h"\n#endif\n' + text


if __name__ == "__main__":
    source, output = map(Path, sys.argv[1:])
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(adapt(source.read_text()))

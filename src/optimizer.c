/* After s7-lean's Optimizer model of python-snap7's snap7/optimizer.py. */
#include "s7/optimizer.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

typedef struct block {
    unsigned area;
    uint32_t db;
    uint64_t start;
    uint64_t length;
    size_t first; /* items[first .. first + count) of the work array */
    size_t count;
} block;

static bool before(const s7_read_item *items, size_t a_pos, size_t b_pos) {
    const s7_read_item *a = &items[a_pos], *b = &items[b_pos];
    if (a->area != b->area) return a->area < b->area;
    if (a->db != b->db) return a->db < b->db;
    if (a->offset != b->offset) return a->offset < b->offset;
    if (a->bit != b->bit) return a->bit < b->bit;
    return b->length <= a->length;
}

/* A stable merge sort of item positions. */
static void sort_positions(const s7_read_item *items, size_t *p, size_t *tmp, size_t n) {
    if (n < 2) return;
    size_t mid = n / 2;
    sort_positions(items, p, tmp, mid);
    sort_positions(items, p + mid, tmp, n - mid);
    size_t i = 0, j = mid, k = 0;
    while (i < mid && j < n) tmp[k++] = before(items, p[i], p[j]) ? p[i++] : p[j++];
    while (i < mid) tmp[k++] = p[i++];
    while (j < n) tmp[k++] = p[j++];
    memcpy(p, tmp, n * sizeof *p);
}

static uint64_t end_of(const s7_read_item *i) { return (uint64_t)i->offset + i->length; }

static bool mergeable(unsigned area) { return area == 0x81 || area == 0x82 || area == 0x83 || area == 0x84; }

void s7_read_plan_free(s7_read_plan *plan) {
    if (plan->packets != NULL) {
        for (size_t i = 0; i < plan->packet_count; i++) {
            for (size_t j = 0; j < plan->packets[i].block_count; j++) free(plan->packets[i].blocks[j].items);
            free(plan->packets[i].blocks);
        }
    }
    free(plan->packets);
    plan->packets = NULL;
    plan->packet_count = 0;
}

static uint64_t max64(uint64_t a, uint64_t b) { return a > b ? a : b; }

s7_status s7_plan_reads(const s7_read_item *items, size_t count, uint32_t max_gap, uint32_t max_block, uint32_t pdu,
                        uint32_t max_items, s7_read_plan *plan) {
    plan->packets = NULL;
    plan->packet_count = 0;
    if (count == 0) return S7_OK;
    if (items == NULL) return S7_ERR_ARGUMENT;
    /* order: sorted positions; split blocks may hold the same position range, so blocks refer to
     * slices of `order` (merging keeps sorted order; splitting keeps a block's item order). */
    size_t *order = malloc(sizeof *order * count), *tmp = malloc(sizeof *tmp * count);
    block *merged = malloc(sizeof *merged * count), *split = malloc(sizeof *split * count);
    s7_status status = S7_ERR_NO_MEMORY;
    if (order == NULL || tmp == NULL || merged == NULL || split == NULL) goto done;
    for (size_t i = 0; i < count; i++) order[i] = i;
    sort_positions(items, order, tmp, count);

    /* merge */
    size_t merged_count = 0;
    {
        const s7_read_item *first = &items[order[0]];
        block b = {first->area, first->db, first->offset, first->length, 0, 1};
        for (size_t k = 1; k < count; k++) {
            const s7_read_item *i = &items[order[k]];
            uint64_t b_end = b.start + b.length;
            if (i->area == b.area && i->db == b.db && mergeable(b.area) && i->offset <= b_end + max_gap &&
                max64(b_end, end_of(i)) - b.start <= max_block) {
                b.length = max64(b_end, end_of(i)) - b.start;
                b.count++;
            } else {
                merged[merged_count++] = b;
                block next = {i->area, i->db, i->offset, i->length, k, 1};
                b = next;
            }
        }
        merged[merged_count++] = b;
    }

    /* split each block into at most pdu - 18 bytes, at item boundaries */
    uint64_t limit = pdu >= 18 ? pdu - 18u : 0;
    size_t split_count = 0;
    for (size_t m = 0; m < merged_count; m++) {
        block *b = &merged[m];
        if (b->length <= limit) {
            split[split_count++] = *b;
            continue;
        }
        const s7_read_item *first = &items[order[b->first]];
        uint64_t start = first->offset, stop = first->offset;
        size_t current_first = b->first, current_count = 0;
        for (size_t k = b->first; k < b->first + b->count; k++) {
            const s7_read_item *i = &items[order[k]];
            uint64_t new_stop = max64(stop, end_of(i));
            if (current_count > 0 && new_stop - start > limit) {
                block piece = {b->area, b->db, start, stop - start, current_first, current_count};
                split[split_count++] = piece;
                start = i->offset;
                stop = end_of(i);
                current_first = k;
                current_count = 1;
            } else {
                stop = new_stop;
                current_count++;
            }
        }
        if (current_count > 0) {
            block piece = {b->area, b->db, start, stop - start, current_first, current_count};
            split[split_count++] = piece;
        }
    }

    /* pack */
    plan->packets = calloc(split_count, sizeof *plan->packets);
    if (plan->packets == NULL) goto done;
    {
        size_t k = 0;
        while (k < split_count) {
            size_t n = 1;
            uint64_t reply = 14 + 4 + split[k].length + split[k].length % 2;
            while (k + n < split_count) {
                uint64_t more = reply + 4 + split[k + n].length + split[k + n].length % 2;
                bool fits = 14 + 12 * (uint64_t)(n + 1) <= pdu && more <= pdu && n < max_items;
                if (!fits) break;
                reply = more;
                n++;
            }
            s7_read_packet *packet = &plan->packets[plan->packet_count++];
            packet->blocks = calloc(n, sizeof *packet->blocks);
            if (packet->blocks == NULL) goto fail;
            packet->block_count = n;
            for (size_t j = 0; j < n; j++) {
                const block *b = &split[k + j];
                s7_read_block *out = &packet->blocks[j];
                out->area = b->area;
                out->db = b->db;
                out->start = (uint32_t)b->start;
                out->length = (uint32_t)b->length;
                out->items = malloc(sizeof *out->items * b->count);
                if (out->items == NULL) goto fail;
                out->item_count = b->count;
                for (size_t q = 0; q < b->count; q++) out->items[q] = order[b->first + q];
            }
            k += n;
        }
    }
    status = S7_OK;
    goto done;
fail:
    s7_read_plan_free(plan);
done:
    free(order);
    free(tmp);
    free(merged);
    free(split);
    return status;
}

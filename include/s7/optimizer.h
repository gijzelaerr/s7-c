/**
 * @file
 * python-snap7's multi-variable read optimizer (`snap7/optimizer.py`), which read_multi_vars and
 * read_tags use: items are sorted, merged into contiguous blocks when they share a byte-addressed
 * area and lie close together, oversized blocks are split at item boundaries, and blocks are packed
 * greedily into packets that fit the negotiated PDU. Each item's bytes are then cut out of its
 * block's reply.
 */
#ifndef S7_OPTIMIZER_H
#define S7_OPTIMIZER_H

#include <stddef.h>
#include <stdint.h>

#include "s7/status.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The most items native Snap7 and python-snap7 put in one read request. */
#define S7_MAX_ITEMS_PER_PDU 20

/** One item to read: `length` bytes at `offset` of an area (counters and timers are not merged). */
typedef struct s7_read_item {
    unsigned area;   /**< the S7 area code (0x84 for DB) */
    uint32_t db;     /**< DB number, 0 outside data blocks */
    uint32_t offset; /**< byte offset */
    uint32_t bit;    /**< bit offset (orders items, else unused) */
    uint32_t length; /**< bytes to read */
} s7_read_item;

/** A contiguous block of one read request. */
typedef struct s7_read_block {
    unsigned area;
    uint32_t db;
    uint32_t start;
    uint32_t length;
    size_t *items;     /**< the positions (in the caller's item array) of the items it holds */
    size_t item_count;
} s7_read_block;

/** The blocks of one request. */
typedef struct s7_read_packet {
    s7_read_block *blocks;
    size_t block_count;
} s7_read_packet;

/** A plan: requests in order. Release it with s7_read_plan_free(). */
typedef struct s7_read_plan {
    s7_read_packet *packets;
    size_t packet_count;
} s7_read_plan;

/** Plan the reads of `count` items: merge items at most `max_gap` bytes apart into blocks of at
 * most `max_block` bytes (python-snap7: 5 and 462), split blocks larger than pdu - 18 bytes and
 * pack at most `max_items` blocks into each request of `pdu` bytes. */
s7_status s7_plan_reads(const s7_read_item *items, size_t count, uint32_t max_gap, uint32_t max_block, uint32_t pdu,
                        uint32_t max_items, s7_read_plan *plan);
void s7_read_plan_free(s7_read_plan *plan);

#ifdef __cplusplus
}
#endif

#endif

# KOS_OP_PUSH_TRY
- **Style**: LABEL. Arg = the except handler's pc, kept on the TRY node.
- **Stack**: Pushes TRY node and a KosSegment (like PUSH_LOOP). Exception dispatch clears the segment before jumping to the handler. POP_TRY promotes the protected result (exactly one value) to the revealed segment and drops the region's segment. Node unwind (e.g. BREAK through TRY) also drops the segment.
- **Pushes:** KOS_DYN_TRY (static extent KOS_EXT_TRY; the node holds the handler pc) and KosSegment.
- **Invariants**: Extent kind KOS_EXT_TRY. The extent table holds no handler pc, only the kind, the push and pop pcs, and the parent.

**Example:** try/except. The handler is inside the block, and both paths reach POP_TRY with one value.

| index | opcode    | arg | arg view | comment |
|------:|-----------|-----|----------|---------|
| 0     | PUSH_TRY  | 4   | 4 (-> 4) | push TRY region; handler at 4 |
| 1     | …       | … | …      | try body; leaves one value |
| 2     | CLEAR_TRY | 0   | 0        | body done; the handler no longer applies |
| 3     | JUMP      | 5   | 5 (-> 5) | skip the handler |
| 4     | …       | … | …      | except handler; leaves one value |
| 5     | POP_TRY   | 0   | 0        | promote the value; pop TRY |


/* mb_region_patch.h -- 256 MB -> 64 MB allocator region granularity patch
 * for Megabonk / OpenBonk 0.1.45 libunity.so (Unity 2023.2.22f1, arm64-v8a).
 *
 * ALL 23 instructions in cluster 0x6566f4 .. 0x65fb10 were individually
 * verified against temp/analysis/libunity.so and match Hero's Adventure's
 * verified 23/23 patch word-for-word.
 *
 * Granularity MUST match MMAP_ARENA_ALIGN (64 MB) in config.h.
 * ALL 23 OR NONE: every `from` word is verified before any write.
 */
#ifndef MB_REGION_PATCH_H
#define MB_REGION_PATCH_H

#include <stdint.h>

typedef struct { uint32_t off, from, to; } MbPatchWord;

static const MbPatchWord MB_REGION_WORDS[] = {
  { 0x006566f4u, 0x12be0009u, 0x12bf8009u }, /* mov w9, #0xfffffff -> #0x3ffffff */
  { 0x006566fcu, 0x92648d35u, 0x92669535u }, /* and x21, x9, #0xfffffffff0000000 -> #0xfffffffffc000000 */
  { 0x00656fa0u, 0xd35cfc28u, 0xd35afc28u }, /* lsr x8, x1, #28 -> #26 */
  { 0x00656fa4u, 0x52a20009u, 0x52a08009u }, /* mov w9, #0x10000000 -> #0x4000000 */
  { 0x0065890cu, 0x52a20009u, 0x52a08009u }, /* mov w9, #0x10000000 -> #0x4000000 */
  { 0x0065b55cu, 0x531c7d2au, 0x531a7d2au }, /* lsr w10, w9, #28 -> #26 */
  { 0x0065b560u, 0x52a2000cu, 0x52a0800cu }, /* mov w12, #0x10000000 -> #0x4000000 */
  { 0x0065b9f8u, 0x12be000au, 0x12bf800au }, /* mov w10, #0xfffffff -> #0x3ffffff */
  { 0x0065ba00u, 0x92648d37u, 0x92669537u }, /* and x23, x9, #0xfffffffff0000000 -> #0xfffffffffc000000 */
  { 0x0065daf8u, 0xd35cdc33u, 0xd35ad433u }, /* ubfx x19, x1, #28, #28 -> #26, #28 */
  { 0x0065dafcu, 0xd35cfd15u, 0xd35afd15u }, /* lsr x21, x8, #28 -> #26 */
  { 0x0065db8cu, 0x52a20008u, 0x52a08008u }, /* mov w8, #0x10000000 -> #0x4000000 */
  { 0x0065df50u, 0xd35cfc28u, 0xd35afc28u }, /* lsr x8, x1, #28 -> #26 */
  { 0x0065df60u, 0x92646c28u, 0x92667428u }, /* and x8, x1, #0xfffffff0000000 -> #0xfffffffc000000 */
  { 0x0065df68u, 0xd35c9c2au, 0xd35a942au }, /* ubfx x10, x1, #28, #12 -> #26, #12 */
  { 0x0065df7cu, 0xb25c6febu, 0xb25e77ebu }, /* mov x11, #-0x1000000000 -> #-0x400000000 */
  { 0x0065df80u, 0xd35cdc29u, 0xd35ad429u }, /* ubfx x9, x1, #28, #28 -> #26, #28 */
  { 0x0065df84u, 0xf2a2000bu, 0xf2a0800bu }, /* movk x11, #0x1000, lsl #16 -> #0x400, lsl #16 */
  { 0x0065dfc4u, 0xcb0a7108u, 0xcb0a6908u }, /* sub x8, x8, x10, lsl #28 -> lsl #26 */
  { 0x0065dfdcu, 0xd368fc28u, 0xd366fc28u }, /* lsr x8, x1, #40 -> #38 */
  { 0x0065dfecu, 0xd35c9c29u, 0xd35a9429u }, /* ubfx x9, x1, #28, #12 -> #26, #12 */
  { 0x0065faf8u, 0xd368fc28u, 0xd366fc28u }, /* lsr x8, x1, #40 -> #38 */
  { 0x0065fb10u, 0xd35c9e89u, 0xd35a9689u }, /* ubfx x9, x20, #28, #12 -> #26, #12 */
};
#define MB_REGION_WORDS_N (sizeof(MB_REGION_WORDS) / sizeof(MB_REGION_WORDS[0]))
#define MB_REGION_GRANULARITY_MB 64

#endif /* MB_REGION_PATCH_H */

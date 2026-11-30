#ifndef FXP_TLSF_H
#define FXP_TLSF_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    FXP_TLSF_ALIGN_LOG2   = 3u,
    FXP_TLSF_ALIGN_SIZE   = 1u << FXP_TLSF_ALIGN_LOG2, /* 8 bytes */
    FXP_TLSF_SL_LOG2      = 3u,
    FXP_TLSF_SL_COUNT     = 1u << FXP_TLSF_SL_LOG2,    /* 8 second-level bins */
    FXP_TLSF_FL_MAX       = 22u,                       /* up to 4 MiB blocks */
    FXP_TLSF_FL_SHIFT     = FXP_TLSF_SL_LOG2 + FXP_TLSF_ALIGN_LOG2, /* 6 (64 B) */
    FXP_TLSF_FL_COUNT     = FXP_TLSF_FL_MAX - FXP_TLSF_FL_SHIFT + 1u, /* 17 */
    FXP_TLSF_MAX_REGIONS  = 4u,
};

struct fxp_tlsf_blk {
    struct fxp_tlsf_blk *prev_phys;
    size_t               size;     /* bit0=FREE, bit1=SENTINEL, bits>=3=total bytes */
    uint32_t             gen;
    uint32_t             user_off; /* offset from blk to returned user ptr */
    struct fxp_tlsf_blk *next_free;
    struct fxp_tlsf_blk *prev_free;
};

struct fxp_tlsf_region {
    uintptr_t start;
    uintptr_t end;
};

struct fxp_tlsf_pool {
    uint32_t              fl_bitmap;
    uint8_t               sl_bitmap[FXP_TLSF_FL_COUNT];
    struct fxp_tlsf_blk  *blocks[FXP_TLSF_FL_COUNT][FXP_TLSF_SL_COUNT];
    struct fxp_tlsf_region regions[FXP_TLSF_MAX_REGIONS];
    uint32_t              region_count;
    uint32_t              gen_counter;
    size_t                total_bytes;
    size_t                used_bytes;
    size_t                peak_bytes;
};

int      fxp_tlsf_init(struct fxp_tlsf_pool *pool, void *base, size_t bytes);
int      fxp_tlsf_add_region(struct fxp_tlsf_pool *pool, void *base, size_t bytes);
void    *fxp_tlsf_alloc(struct fxp_tlsf_pool *pool, size_t bytes, size_t align);
void    *fxp_tlsf_realloc(struct fxp_tlsf_pool *pool, void *ptr, size_t new_bytes);
void     fxp_tlsf_free(struct fxp_tlsf_pool *pool, void *ptr);
int      fxp_tlsf_owns(const struct fxp_tlsf_pool *pool, const void *ptr);
size_t   fxp_tlsf_avail(const struct fxp_tlsf_pool *pool);
size_t   fxp_tlsf_used(const struct fxp_tlsf_pool *pool);
size_t   fxp_tlsf_peak(const struct fxp_tlsf_pool *pool);
uint32_t fxp_tlsf_mark(struct fxp_tlsf_pool *pool);
int      fxp_tlsf_rewind(struct fxp_tlsf_pool *pool, uint32_t mark);

#ifdef __cplusplus
}
#endif

#endif /* FXP_TLSF_H */

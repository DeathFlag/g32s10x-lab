#ifndef CPR_TEST_RISCV_AIE_H
#define CPR_TEST_RISCV_AIE_H
// Clang vector equivalents for the subset used by graphics3d. Test include path only.
#include <stdint.h>
#include "sim_aie.h"
typedef int16_t aie_vint16_t __attribute__((vector_size(16)));
typedef int32_t aie_vint32_t __attribute__((vector_size(16)));
typedef uint32_t aie_vuint32_t __attribute__((vector_size(16)));
typedef aie_vint16_t aie_vbool16_t;
static inline aie_vint32_t _aie_mfcpuw(int32_t x) { return (aie_vint32_t){x, x, x, x}; }
static inline aie_vint16_t _aie_mfcpuh(int16_t x) { return (aie_vint16_t){x, x, x, x, x, x, x, x}; }
#define _aie_liw _aie_mfcpuw
#define _aie_minuh __builtin_elementwise_min
#define _aie_maxuh __builtin_elementwise_max
#define _aie_maxsw __builtin_elementwise_max
#define _aie_satuuwh(a) _aie_minuh((a), (aie_vuint32_t)_aie_mfcpuw(65535))
#define _aie_srliw(x, n) ((x) >> (n))
#define _aie_sraih(x, n) ((x) >> (n))
#define _aie_sllih(x, n) ((aie_vint16_t)((aie_vuint16_t)(x) << (n)))
static inline aie_vint32_t _aie_addw(aie_vint32_t a, aie_vint32_t b) {
    return (aie_vint32_t)((aie_vuint32_t)a + (aie_vuint32_t)b);
}
#define _aie_addh(a, b) ((aie_vint16_t)((aie_vuint16_t)(a) + (aie_vuint16_t)(b)))
#define _aie_mulh(a, b) ((aie_vint16_t)((aie_vuint16_t)(a) * (aie_vuint16_t)(b)))
#define _aie_pcltuh(a, b) ((a) < (b))
#define _aie_pcleuh(a, b) ((a) <= (b))
#define _aie_pand_b16(a, b) ((a) & (b))
static inline int _aie_pcpop_b16(aie_vbool16_t v) {
    int n = 0;
    for (int j = 0; j < 8; j++)
        n += v[j] != 0;
    return n;
}
static inline aie_vuint16_t _aie_lavh(const aie_vint16_t *p, int offset) {
    aie_vuint16_t v;
    __builtin_memcpy(&v, (const char *)p + offset, 16);
    return v;
}
static inline void _aie_savh_m(aie_vbool16_t mask, aie_vuint16_t v, aie_vint16_t *p, int offset) {
    uint16_t *out = (uint16_t *)((char *)p + offset);
    for (int j = 0; j < 8; j++)
        if (mask[j])
            out[j] = v[j];
}
#endif

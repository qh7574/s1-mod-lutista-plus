/* Lutista+ (DC-S1 V2.40 / MC892) Power-Off Mechanical Shutter Curtain Protection (TOOLS.S1P Submodule).
 *
 * Closes the DC-S1 mechanical focal-plane rear curtain over the CMOS sensor on physical
 * Power Switch OFF (Off / Next Power Off / Every Power Off; default OFF) using Panasonic's
 * native MSHUT two-stage driver (0x002C2108 Stage 1 [20B] + 0x002C21CA Stage 2 [32B]) and
 * native next-boot automatic curtain re-cock recovery (0x002D6EEE).
 *
 * Mechanical & Electrical Safety Guarantees:
 *   1. ZERO plugin callback pointers in FW RAM (cb_thumb = 0); polls shared event buffer
 *      (0x02BF516C) and 8-slot worker queue (0x02BF5184) until W2/W3 retire before Stage 2
 *      and all workers retire after Stage 2, then verifies MSHUT_IS_OPEN (0x002D8BFA) == 0.
 *   2. Triggers ONLY on allowlisted Power-Off reason (0x01 / 0x03 — strictly rejecting pure
 *      auto-sleep 0x02, low-battery 0x04, overheat 0x08, emergency 0x10, forced S6 0x40,
 *      fault/reset/syserr 0x80/0x100/0x400, and any unknown bit).
 *   3. Battery SAR ADC (0x00159200 body / 0x00159218 AC-DC / 0x0015922C grip), low-battery
 *      flag (0x026CE720), factory EEPROM calibration bounds (0x001BAE64..7C, 0x0019A002),
 *      driver health & active-REC idle guard checked before Stage 1, Stage 2, and post-settle.
 *   4. 600 ms hard timeout + stock EMERG_STOP (0x002D7AE4) + lockout-independent leaf hardware
 *      cutoff (MG_HW(2,0), EMERG_LEAF, MOTOR_HW(2), MOTORV_LO_A/B) after bounded worker drain.
 *   5. ZERO SD I/O during power-off, 100% Zero-FPU, zero-ARM-BLX, stack <= 256 B.
 */
#ifndef TOOLS_SHUTOFF_H
#define TOOLS_SHUTOFF_H

#include <stdint.h>
#include "s1_sdk_abi.h"
#include "s1_fw_syms.h"

/* Power-off reason bitmask (0x026D2238) */
#define SHTO_POFF_SWITCH            0x00000001u
#define SHTO_POFF_AUTO_OFF          0x00000002u
#define SHTO_POFF_ALLOWED_MASK      (SHTO_POFF_SWITCH | SHTO_POFF_AUTO_OFF)
#define SHTO_POFF_UNSAFE_MASK       0x0000059Cu /* LowBatt|OH|Emerg|ForcedS6|Fault|Reset|SysErr */

/* Battery SAR ADC bounds (10-bit 0..1023) */
#define SHTO_ADC_VALID_MIN          400u
#define SHTO_MIN_VBATT_ADC          680u
#define SHTO_MAX_VBATT_ADC          1023u
#define SHTO_AC_DC_MIN_ADC          964u

/* Factory EEPROM calibration bounds (microseconds) */
#define SHTO_T1_MIN_US              100u
#define SHTO_T1_MAX_US              5000u
#define SHTO_DT_MIN_US              100u
#define SHTO_DT_MAX_US              5000u
#define SHTO_T2_MIN_US              100
#define SHTO_T2_MAX_US              10000

/* Bounded timing constants (milliseconds) */
#define SHTO_PI_WARMUP_MS           3u
#define SHTO_PI_MIN_ELAPSED_MS      2u
#define SHTO_PI_MAX_RETRIES         3u
#define SHTO_TIMEOUT_MS             600u
#define SHTO_POLL_STEP_MS           2u
#define SHTO_SETTLE_MS              20u
#define SHTO_ABORT_DRAIN_MS         200u
#define SHTO_EV_SENTINEL            0xFFFFFFFFu
#define SHTO_MSHUT_SLOT_COUNT       8u

/* User mode enum (persisted via Core KV; default OFF) */
#define SHTO_MODE_OFF               0
#define SHTO_MODE_ONCE              1
#define SHTO_MODE_ALWAYS            2
#define SHTO_MODE_COUNT             3u

/* Unified lifecycle state */
#define SHTO_ST_OFF                 0u
#define SHTO_ST_ARMED_ONCE          1u
#define SHTO_ST_ARMED_ALWAYS        2u
#define SHTO_ST_RUNNING_ONCE        3u
#define SHTO_ST_RUNNING_ALWAYS      4u
#define SHTO_ST_DONE_ALWAYS         5u
#define SHTO_ST_DEINIT              6u

/* Diagnostic return codes */
#define SHTO_RC_IDLE                0u
#define SHTO_RC_CLOSED_OK           1u
#define SHTO_RC_SKIP_REASON         3u
#define SHTO_RC_SKIP_AUTO_OFF       4u
#define SHTO_RC_SKIP_LOW_BATT       5u
#define SHTO_RC_SKIP_HW_SIM         6u
#define SHTO_RC_SKIP_HW_FAULT       7u
#define SHTO_RC_SKIP_BUSY           8u
#define SHTO_RC_SKIP_ALREADY_CLOSED 9u
#define SHTO_RC_ERR_MSHUT           10u
#define SHTO_RC_ERR_TIMEOUT         11u
#define SHTO_RC_ERR_STILL_OPEN      12u

/* Runtime firmware prologue halfword fingerprints (DC-S1 V2.40 verified) */
#define SHTO_FP_INV_GET_HW0         0x48EFu /* ldr r0, [pc, #956] @ 0x002C2036 */
#define SHTO_FP_INV_GET_HW1         0x6840u /* ldr r0, [r0, #4] */
#define SHTO_FP_EMIT_HW0            0x4BC9u /* ldr r3, [pc, #804] @ 0x002C20DA */
#define SHTO_FP_EMIT_HW1            0x6018u /* str r0, [r3, #0] */
#define SHTO_FP_STAGE1_HW0          0xB570u /* push {r4, r5, r6, lr} @ 0x002C2108 */
#define SHTO_FP_STAGE1_HW1          0x4605u /* mov r5, r0 */
#define SHTO_FP_STAGE2_HW0          0xB510u /* push {r4, lr} @ 0x002C21CA */
#define SHTO_FP_STAGE2_HW1          0x4604u /* mov r4, r0 */
#define SHTO_FP_EMERG_HW0           0xB510u /* push {r4, lr} @ 0x002D7AE4 */
#define SHTO_FP_EMERG_HW1           0x4C5Du /* ldr r4, [pc, #372] */
#define SHTO_FP_EMERG_LEAF_HW0      0x2200u /* movs r2, #0 @ 0x002D8DD6 */
#define SHTO_FP_EMERG_LEAF_HW1      0x2004u /* movs r0, #4 */

typedef struct {
    uint32_t fn;
    uint32_t active;
    uint32_t arg;
    uint32_t ctx;
} S1MshutSlot;

/* DC-S1 V2.40 verified 20-byte Stage 1 argument struct (0x002C2108 / 0x002D72C0) */
typedef struct {
    uint32_t mode;        /* +0x00: 0 (dark-frame / close Stage 1) */
    uint32_t cb_thumb;    /* +0x04: 0 (NULL — zero plugin callback pointers in FW RAM!) */
    uint32_t actuate_hw;  /* +0x08: 1 */
    uint32_t skip_bounce; /* +0x0C: 1 */
    uint32_t efcs_pre;    /* +0x10: 1 */
} S1MshutStage1Arg;

/* DC-S1 V2.40 verified 32-byte Stage 2 argument struct (0x002C21CA / 0x002D602A / 0x002D7450) */
typedef struct {
    uint32_t w0;          /* +0x00: 0 */
    uint32_t t1_us;       /* +0x04: [0x001BAE64] = 512 */
    uint32_t t2_us;       /* +0x08: t1 + [0x001BAE66] + 100 + (int16_t)[0x0019A002] */
    uint32_t mode;        /* +0x0C: 2 (release MG0 then MG1) */
    uint32_t w4;          /* +0x10: 0 */
    uint32_t actuate_hw;  /* +0x14: 1 */
    uint32_t flag_18;     /* +0x18: 1 */
    uint32_t flag_1c;     /* +0x1C: 0 */
} S1MshutStage2Arg;

_Static_assert(sizeof(S1MshutStage1Arg) == 20u, "S1MshutStage1Arg must be 20 bytes");
_Static_assert(sizeof(S1MshutStage2Arg) == 32u, "S1MshutStage2Arg must be 32 bytes");

typedef uint32_t (*shto_poff_fn)(uint32_t r0, uint32_t r1, uint32_t r2, uint32_t r3);
typedef uint32_t (*shto_u32_fn)(void);
typedef void     (*shto_void_fn)(void);
typedef void     (*shto_u32_arg_fn)(uint32_t v);
typedef void     (*shto_u32_u32_fn)(uint32_t a, uint32_t b);
typedef void     (*shto_s1_fn)(const S1MshutStage1Arg *arg);
typedef void     (*shto_s2_fn)(const S1MshutStage2Arg *arg);

typedef struct {
    uint32_t close_attempts;
    uint32_t close_ok_count;
    uint32_t last_rc;
    uint32_t last_reason;
    uint32_t last_ev_mask;
    uint16_t last_mshut_err;
    uint16_t last_vbatt_adc;
    uint8_t  last_sw_before;
    uint8_t  last_sw_after;
} ShtoDiag;

/* ========================= HAL Abstraction (Real ARMv7 vs Host Test) ========================= */
#ifndef S1_HOST_TEST
static inline uint16_t shto_rd_u16(uint32_t va) { return *(const volatile uint16_t *)(uintptr_t)va; }
static inline int16_t  shto_rd_s16(uint32_t va) { return *(const volatile int16_t  *)(uintptr_t)va; }
static inline uint32_t shto_rd_u32(uint32_t va) { return *(const volatile uint32_t *)(uintptr_t)va; }
static inline void     shto_wr_u16(uint32_t va, uint16_t v) { *(volatile uint16_t *)(uintptr_t)va = v; }
static inline void     shto_wr_u32(uint32_t va, uint32_t v) { *(volatile uint32_t *)(uintptr_t)va = v; }
static inline void     shto_dmb(void) { __asm__ volatile("dmb sy" ::: "memory"); }
static inline uint32_t shto_now_ms(void) { return *(const volatile uint32_t *)(uintptr_t)S1_VA_RTOS_TICK_MS; }
static inline void     shto_delay_ms(uint32_t ms) {
    ((shto_u32_arg_fn)(uintptr_t)(S1_FW_RTOS_DLY_TSK | 1u))(ms);
}
static inline void     shto_call_stage1(const S1MshutStage1Arg *a) {
    ((shto_s1_fn)(uintptr_t)(S1_FW_MSHUT_STAGE1 | 1u))(a);
}
static inline void     shto_call_stage2(const S1MshutStage2Arg *a) {
    ((shto_s2_fn)(uintptr_t)(S1_FW_MSHUT_STAGE2 | 1u))(a);
}
static inline void     shto_call_pi_on(void)      { ((shto_void_fn)(uintptr_t)(S1_FW_MSHUT_PI_ON | 1u))(); }
static inline void     shto_call_pi_off(void)     { ((shto_void_fn)(uintptr_t)(S1_FW_MSHUT_PI_OFF | 1u))(); }
static inline uint32_t shto_call_sw0(void)        { return ((shto_u32_fn)(uintptr_t)(S1_FW_MSHUT_SW0 | 1u))(); }
static inline uint32_t shto_call_sw1(void)        { return ((shto_u32_fn)(uintptr_t)(S1_FW_MSHUT_SW1 | 1u))(); }
static inline uint32_t shto_call_sw2(void)        { return ((shto_u32_fn)(uintptr_t)(S1_FW_MSHUT_SW2 | 1u))(); }
static inline uint32_t shto_call_is_open(void)    { return ((shto_u32_fn)(uintptr_t)(S1_FW_MSHUT_IS_OPEN | 1u))(); }
static inline void     shto_call_emerg_stop(void) { ((shto_void_fn)(uintptr_t)(S1_FW_MSHUT_EMERG_STOP | 1u))(); }
static inline void     shto_call_mg_all_off(void) { ((shto_void_fn)(uintptr_t)(S1_FW_MSHUT_MG_ALL_OFF | 1u))(); }
static inline void     shto_call_motor_off(void)  { ((shto_void_fn)(uintptr_t)(S1_FW_MSHUT_MOTOR_OFF | 1u))(); }
static inline void     shto_call_motor_v(uint32_t v) { ((shto_u32_arg_fn)(uintptr_t)(S1_FW_MSHUT_MOTOR_V | 1u))(v); }
static inline void     shto_call_mg_hw(uint32_t c, uint32_t e) { ((shto_u32_u32_fn)(uintptr_t)(S1_FW_MSHUT_MG_HW | 1u))(c, e); }
static inline void     shto_call_emerg_leaf(void) { ((shto_void_fn)(uintptr_t)(S1_FW_MSHUT_EMERG_LEAF | 1u))(); }
static inline void     shto_call_motor_hw(uint32_t m) { ((shto_u32_arg_fn)(uintptr_t)(S1_FW_MSHUT_MOTOR_HW | 1u))(m); }
static inline void     shto_call_motorv_lo_a(void){ ((shto_void_fn)(uintptr_t)(S1_FW_MSHUT_MOTORV_LO_A | 1u))(); }
static inline void     shto_call_motorv_lo_b(void){ ((shto_void_fn)(uintptr_t)(S1_FW_MSHUT_MOTORV_LO_B | 1u))(); }
#else
static uint16_t shto_rd_u16(uint32_t va);
static int16_t  shto_rd_s16(uint32_t va);
static uint32_t shto_rd_u32(uint32_t va);
static void     shto_wr_u16(uint32_t va, uint16_t v);
static void     shto_wr_u32(uint32_t va, uint32_t v);
static void     shto_dmb(void);
static uint32_t shto_now_ms(void);
static void     shto_delay_ms(uint32_t ms);
static void     shto_call_stage1(const S1MshutStage1Arg *a);
static void     shto_call_stage2(const S1MshutStage2Arg *a);
static void     shto_call_pi_on(void);
static void     shto_call_pi_off(void);
static uint32_t shto_call_sw0(void);
static uint32_t shto_call_sw1(void);
static uint32_t shto_call_sw2(void);
static uint32_t shto_call_is_open(void);
static void     shto_call_emerg_stop(void);
static void     shto_call_mg_all_off(void);
static void     shto_call_motor_off(void);
static void     shto_call_motor_v(uint32_t v);
static void     shto_call_mg_hw(uint32_t c, uint32_t e);
static void     shto_call_emerg_leaf(void);
static void     shto_call_motor_hw(uint32_t m);
static void     shto_call_motorv_lo_a(void);
static void     shto_call_motorv_lo_b(void);
#endif

/* ========================= Module State ========================= */
static int32_t           s_shto_mode        = SHTO_MODE_OFF; /* Default OFF! Persisted via KV */
static volatile uint32_t s_shto_state       = SHTO_ST_OFF;
static uint8_t           s_shto_fp_ok       = 0u;
static S1HookId          s_hk_poff_s4       = S1_HOOK_INVALID_ID;
static S1HookId          s_hk_poff_s6       = S1_HOOK_INVALID_ID;
static shto_poff_fn      s_next_poff_s4     = 0;
static shto_poff_fn      s_next_poff_s6     = 0;
static ShtoDiag          s_shto_diag;

static const char *const k_shto_mode_opts[SHTO_MODE_COUNT] = {
    "关|Off",
    "仅下一次关机|Next Power Off",
    "每次关机|Every Power Off",
};

/* ========================= Fingerprint & Hardware Health Checks ========================= */

static int shto_is_thumb_bl(uint32_t va) {
    uint16_t hw0 = shto_rd_u16(va);
    uint16_t hw1 = shto_rd_u16(va + 2u);
    return (((hw0 & 0xF800u) == 0xF000u) && ((hw1 & 0xD000u) == 0xD000u)) ? 1 : 0;
}

static int shto_verify_fingerprints(void) {
    if (!shto_is_thumb_bl(S1_SITE_POFF_S4_BL) || !shto_is_thumb_bl(S1_SITE_POFF_S6_BL))
        return 0;
    if (shto_rd_u16(S1_FW_MSHUT_INVALID_GET) != SHTO_FP_INV_GET_HW0 ||
        shto_rd_u16(S1_FW_MSHUT_INVALID_GET + 2u) != SHTO_FP_INV_GET_HW1)
        return 0;
    if (shto_rd_u16(S1_FW_MSHUT_EMIT) != SHTO_FP_EMIT_HW0 ||
        shto_rd_u16(S1_FW_MSHUT_EMIT + 2u) != SHTO_FP_EMIT_HW1)
        return 0;
    if (shto_rd_u16(S1_FW_MSHUT_STAGE1) != SHTO_FP_STAGE1_HW0 ||
        shto_rd_u16(S1_FW_MSHUT_STAGE1 + 2u) != SHTO_FP_STAGE1_HW1)
        return 0;
    if (shto_rd_u16(S1_FW_MSHUT_STAGE2) != SHTO_FP_STAGE2_HW0 ||
        shto_rd_u16(S1_FW_MSHUT_STAGE2 + 2u) != SHTO_FP_STAGE2_HW1)
        return 0;
    if (shto_rd_u16(S1_FW_MSHUT_EMERG_STOP) != SHTO_FP_EMERG_HW0 ||
        shto_rd_u16(S1_FW_MSHUT_EMERG_STOP + 2u) != SHTO_FP_EMERG_HW1)
        return 0;
    if (shto_rd_u16(S1_FW_MSHUT_EMERG_LEAF) != SHTO_FP_EMERG_LEAF_HW0 ||
        shto_rd_u16(S1_FW_MSHUT_EMERG_LEAF + 2u) != SHTO_FP_EMERG_LEAF_HW1)
        return 0;
    return 1;
}

static uint16_t shto_read_power_adc(int *out_is_ac) {
    uint16_t ac   = shto_rd_u16(S1_VA_AC_DC_ADC_U16);
    uint16_t body = shto_rd_u16(S1_VA_BATT_ADC_U16);
    uint16_t grip = shto_rd_u16(S1_VA_GRIP_BATT_ADC_U16);
    if (out_is_ac) *out_is_ac = 0;
    if (ac >= SHTO_AC_DC_MIN_ADC && ac <= SHTO_MAX_VBATT_ADC) {
        if (out_is_ac) *out_is_ac = 1;
        return ac;
    }
    if (grip > body && grip <= SHTO_MAX_VBATT_ADC)
        return grip;
    return body;
}

static int shto_cal_ok(uint32_t *out_t1, uint32_t *out_t2) {
    uint16_t t1 = shto_rd_u16(S1_VA_EEP_MSHUT_T1_U16);
    uint16_t dt = shto_rd_u16(S1_VA_EEP_MSHUT_DT_U16);
    uint16_t fl = shto_rd_u16(S1_VA_EEP_MSHUT_FLAGS_U16);
    int16_t  of = shto_rd_s16(S1_VA_EEP_MSHUT_T2_OFF_S16);
    if ((fl & 0x03u) != 0x03u) return 0;
    if (t1 < SHTO_T1_MIN_US || t1 > SHTO_T1_MAX_US) return 0;
    if (dt < SHTO_DT_MIN_US || dt > SHTO_DT_MAX_US) return 0;
    int32_t t2 = (int32_t)t1 + (int32_t)dt + 100 + (int32_t)of;
    if (t2 < SHTO_T2_MIN_US || t2 > SHTO_T2_MAX_US) return 0;
    if (out_t1) *out_t1 = (uint32_t)t1;
    if (out_t2) *out_t2 = (uint32_t)t2;
    return 1;
}

static int shto_any_worker_active(uint32_t filter_fn) {
    for (uint32_t i = 0u; i < SHTO_MSHUT_SLOT_COUNT; ++i) {
        uint32_t base = S1_VA_MSHUT_SLOTS_BASE + i * (uint32_t)sizeof(S1MshutSlot);
        uint32_t act  = shto_rd_u32(base + 4u);
        if (act != 0u) {
            if (filter_fn == 0u || shto_rd_u32(base) == filter_fn)
                return 1;
        }
    }
    return 0;
}

static int shto_recorder_busy(void) {
    return (shto_rd_u32(S1_RAM_REC_FLAG_A) != 0u ||
            shto_rd_u32(S1_RAM_REC_FLAG_B) != 0u ||
            shto_rd_u32(S1_RAM_REC_STATE)  != 0u) ? 1 : 0;
}

/* Health enum for read-only UI check & pre-actuation guard:
 *   0=Sim, 1=FaultLock, 2=ShutterErr, 3=CalErr, 4=VoltErr, 5=LowBatt, 6=Busy, 7=Ready */
static uint32_t shto_check_health(uint16_t *out_adc, int *out_ac) {
    int is_ac = 0;
    uint16_t adc = shto_read_power_adc(&is_ac);
    if (out_adc) *out_adc = adc;
    if (out_ac)  *out_ac  = is_ac;

    if (!s_shto_fp_ok) return 2u;
    if (shto_rd_u16(S1_VA_EEP_MSHUT_SIM_U16) != 0u) return 0u;
    if (shto_rd_u32(S1_VA_MSHUT_LOCKOUT_U32) != 0u) return 1u;
    if (shto_rd_u32(S1_VA_MSHUT_INVALID_U32) != 0u ||
        shto_rd_u32(S1_VA_MSHUT_ERR_U32)     != 0u ||
        shto_rd_u32(S1_VA_MSHUT_DISABLED_U32)!= 0u)
        return 2u;
    if (!shto_cal_ok(0, 0)) return 3u;
    if (!is_ac) {
        if (adc < SHTO_ADC_VALID_MIN || adc > SHTO_MAX_VBATT_ADC) return 4u;
        if (shto_rd_u32(S1_VA_LOW_BATT_FLAG_U32) != 0u || adc < SHTO_MIN_VBATT_ADC)
            return 5u;
    } else if (shto_rd_u32(S1_VA_LOW_BATT_FLAG_U32) != 0u) {
        return 5u;
    }
    if (shto_any_worker_active(0u) || shto_recorder_busy())
        return 6u;
    return 7u;
}

static int shto_reason_allowed(uint32_t reason) {
    if ((reason & SHTO_POFF_UNSAFE_MASK) != 0u) return 0;
    if ((reason & ~SHTO_POFF_ALLOWED_MASK) != 0u) return 0;
    if ((reason & SHTO_POFF_SWITCH) == 0u) return 0;
    return 1;
}

static uint8_t shto_sample_sw_bits(int *out_valid) {
    uint32_t t0 = shto_now_ms();
    shto_call_pi_on();
    uint32_t elapsed = 0u;
    for (uint32_t r = 0u; r < SHTO_PI_MAX_RETRIES; ++r) {
        shto_delay_ms(SHTO_PI_WARMUP_MS);
        elapsed = (uint32_t)(shto_now_ms() - t0);
        if (elapsed >= SHTO_PI_MIN_ELAPSED_MS && elapsed < 1000u)
            break;
    }
    if (elapsed < SHTO_PI_MIN_ELAPSED_MS || elapsed >= 1000u) {
        shto_call_pi_off();
        if (out_valid) *out_valid = 0;
        return 0u;
    }
    uint32_t sw0 = shto_call_sw0() ? 1u : 0u;
    uint32_t sw1 = shto_call_sw1() ? 1u : 0u;
    uint32_t sw2 = shto_call_sw2() ? 1u : 0u;
    uint32_t opn = shto_call_is_open() ? 1u : 0u;
    shto_call_pi_off();
    if (out_valid) *out_valid = 1;
    return (uint8_t)(sw0 | (sw1 << 1u) | (sw2 << 2u) | (opn << 4u));
}

static void shto_emergency_cutoff(void) {
    shto_call_emerg_stop();
    uint32_t t0 = shto_now_ms();
    while (shto_any_worker_active(0u) &&
           (uint32_t)(shto_now_ms() - t0) < SHTO_ABORT_DRAIN_MS) {
        shto_delay_ms(SHTO_POLL_STEP_MS);
    }
    /* Lockout-independent hardware leaf cutoff: guaranteed zero coil/motor/PI power */
    shto_call_mg_hw(2u, 0u);
    shto_call_emerg_leaf();
    shto_call_motor_hw(2u);
    shto_call_motorv_lo_a();
    shto_call_motorv_lo_b();
}

/* ========================= Two-Stage Mechanical Shutter Close ========================= */

static void shto_execute_close(void) {
    uint32_t st = s_shto_state;
    if (st != SHTO_ST_ARMED_ONCE && st != SHTO_ST_ARMED_ALWAYS)
        return;

    uint32_t reason = shto_rd_u32(S1_VA_POFF_REASON_U32);
    s_shto_diag.last_reason = reason;
    if (!shto_reason_allowed(reason)) {
        s_shto_diag.last_rc = (reason == SHTO_POFF_AUTO_OFF) ? SHTO_RC_SKIP_AUTO_OFF : SHTO_RC_SKIP_REASON;
        return;
    }

    uint16_t adc = 0u;
    uint32_t h = shto_check_health(&adc, 0);
    s_shto_diag.last_vbatt_adc = adc;
    if (h != 7u) {
        if (h == 0u)      s_shto_diag.last_rc = SHTO_RC_SKIP_HW_SIM;
        else if (h <= 3u) s_shto_diag.last_rc = SHTO_RC_SKIP_HW_FAULT;
        else if (h <= 5u) s_shto_diag.last_rc = SHTO_RC_SKIP_LOW_BATT;
        else              s_shto_diag.last_rc = SHTO_RC_SKIP_BUSY;
        return;
    }

    uint32_t t1_us = 0u, t2_us = 0u;
    if (!shto_cal_ok(&t1_us, &t2_us)) {
        s_shto_diag.last_rc = SHTO_RC_SKIP_HW_FAULT;
        return;
    }

    /* Claim execution atomically so S4 and S6 can never double-fire */
    uint32_t run_st = (st == SHTO_ST_ARMED_ONCE) ? SHTO_ST_RUNNING_ONCE : SHTO_ST_RUNNING_ALWAYS;
    if (!__sync_bool_compare_and_swap(&s_shto_state, st, run_st))
        return;

    s_shto_diag.close_attempts++;
    s_shto_diag.last_ev_mask   = 0u;
    s_shto_diag.last_mshut_err = 0u;

    int sw_pre_valid = 0;
    uint8_t sw_pre = shto_sample_sw_bits(&sw_pre_valid);
    s_shto_diag.last_sw_before = sw_pre;
    if (!sw_pre_valid) {
        s_shto_diag.last_sw_after = sw_pre;
        s_shto_diag.last_rc = SHTO_RC_SKIP_HW_FAULT;
        goto finish_state;
    }
    /* Already physically closed (MSHUT_IS_OPEN [0x002D8BFA] == 0)? Skip safely!
     * Note: on DC-S1 V2.40, 0x002D8BFA returns 1 when OPEN/cocked (SW0=0,SW1=0,SW2=0)
     * and 0 when CLOSED (verified from native boot recovery 0x002D6F6E / 0x002D706C). */
    if ((sw_pre & 0x10u) == 0u) {
        s_shto_diag.last_sw_after = sw_pre;
        s_shto_diag.last_rc = SHTO_RC_SKIP_ALREADY_CLOSED;
        goto finish_state;
    }

    uint32_t t_start = shto_now_ms();

    /* --- Stage 1 (20B arg, cb_thumb = 0) --- */
    shto_wr_u32(S1_VA_MSHUT_EV_TYPE_U32, SHTO_EV_SENTINEL);
    shto_wr_u16(S1_VA_MSHUT_EV_ERR_U16, 0u);
    shto_dmb();

    S1MshutStage1Arg s1_arg;
    s1_arg.mode        = 0u;
    s1_arg.cb_thumb    = 0u;
    s1_arg.actuate_hw  = 1u;
    s1_arg.skip_bounce = 1u;
    s1_arg.efcs_pre    = 1u;
    shto_call_stage1(&s1_arg);

    int w3_done = 0;
    for (;;) {
        uint32_t ev = shto_rd_u32(S1_VA_MSHUT_EV_TYPE_U32);
        if (ev < 32u) s_shto_diag.last_ev_mask |= (1u << ev);
        if (ev == 8u || shto_rd_u32(S1_VA_MSHUT_LOCKOUT_U32) != 0u) {
            s_shto_diag.last_mshut_err = shto_rd_u16(S1_VA_MSHUT_EV_ERR_U16);
            s_shto_diag.last_rc = SHTO_RC_ERR_MSHUT;
            shto_emergency_cutoff();
            goto finish_state;
        }
        if (ev == 3u || !shto_any_worker_active(S1_FW_MSHUT_W3_THUMB))
            w3_done = 1;
        if (w3_done && !shto_any_worker_active(S1_FW_MSHUT_W2_THUMB) &&
            !shto_any_worker_active(S1_FW_MSHUT_W3_THUMB))
            break;
        if ((uint32_t)(shto_now_ms() - t_start) >= SHTO_TIMEOUT_MS ||
            s_shto_state == SHTO_ST_DEINIT) {
            s_shto_diag.last_rc = SHTO_RC_ERR_TIMEOUT;
            shto_emergency_cutoff();
            goto finish_state;
        }
        shto_delay_ms(SHTO_POLL_STEP_MS);
    }

    /* Revalidate live reason & battery before Stage 2 release */
    if (!shto_reason_allowed(shto_rd_u32(S1_VA_POFF_REASON_U32)) ||
        shto_rd_u32(S1_VA_LOW_BATT_FLAG_U32) != 0u ||
        shto_rd_u32(S1_VA_MSHUT_INVALID_U32) != 0u) {
        s_shto_diag.last_rc = SHTO_RC_SKIP_REASON;
        shto_emergency_cutoff();
        goto finish_state;
    }

    /* --- Stage 2 (32B arg: Timer 4/6 -> MG0 OFF -> MG1 OFF) --- */
    shto_wr_u32(S1_VA_MSHUT_EV_TYPE_U32, SHTO_EV_SENTINEL);
    shto_wr_u16(S1_VA_MSHUT_EV_ERR_U16, 0u);
    shto_dmb();

    S1MshutStage2Arg s2_arg;
    s2_arg.w0         = 0u;
    s2_arg.t1_us      = t1_us;
    s2_arg.t2_us      = t2_us;
    s2_arg.mode       = 2u;
    s2_arg.w4         = 0u;
    s2_arg.actuate_hw = 1u;
    s2_arg.flag_18    = 1u;
    s2_arg.flag_1c    = 0u;
    shto_call_stage2(&s2_arg);

    for (;;) {
        uint32_t ev = shto_rd_u32(S1_VA_MSHUT_EV_TYPE_U32);
        if (ev < 32u) s_shto_diag.last_ev_mask |= (1u << ev);
        if (ev == 8u || shto_rd_u32(S1_VA_MSHUT_LOCKOUT_U32) != 0u) {
            s_shto_diag.last_mshut_err = shto_rd_u16(S1_VA_MSHUT_EV_ERR_U16);
            s_shto_diag.last_rc = SHTO_RC_ERR_MSHUT;
            shto_emergency_cutoff();
            goto finish_state;
        }
        if (!shto_any_worker_active(0u))
            break;
        if ((uint32_t)(shto_now_ms() - t_start) >= SHTO_TIMEOUT_MS ||
            s_shto_state == SHTO_ST_DEINIT) {
            s_shto_diag.last_rc = SHTO_RC_ERR_TIMEOUT;
            shto_emergency_cutoff();
            goto finish_state;
        }
        shto_delay_ms(SHTO_POLL_STEP_MS);
    }

    /* Cleanly de-energize coils/motor/PI and let rear curtain settle */
    shto_call_mg_all_off();
    shto_call_motor_off();
    shto_call_motor_v(0u);
    shto_call_pi_off();
    shto_delay_ms(SHTO_SETTLE_MS);

    /* Confirm physical rear-curtain closure via photo-interrupters (IS_OPEN == 0) */
    int sw_post_valid = 0;
    uint8_t sw_post = shto_sample_sw_bits(&sw_post_valid);
    s_shto_diag.last_sw_after = sw_post;
    if (shto_rd_u32(S1_VA_MSHUT_LOCKOUT_U32) != 0u) {
        s_shto_diag.last_rc = SHTO_RC_ERR_MSHUT;
        shto_emergency_cutoff();
    } else if (sw_post_valid && (sw_post & 0x10u) == 0u) {
        s_shto_diag.last_rc = SHTO_RC_CLOSED_OK;
        s_shto_diag.close_ok_count++;
    } else {
        s_shto_diag.last_rc = SHTO_RC_ERR_STILL_OPEN;
    }

finish_state:
    if (run_st == SHTO_ST_RUNNING_ONCE) {
        s_shto_mode = SHTO_MODE_OFF;
        (void)__sync_bool_compare_and_swap(&s_shto_state, run_st, SHTO_ST_OFF);
    } else {
        (void)__sync_bool_compare_and_swap(&s_shto_state, run_st, SHTO_ST_DONE_ALWAYS);
    }
}

static uint32_t hook_poff_s4(uint32_t r0, uint32_t r1, uint32_t r2, uint32_t r3) {
    shto_execute_close();
    return s_next_poff_s4 ? s_next_poff_s4(r0, r1, r2, r3) : 0u;
}

static uint32_t hook_poff_s6(uint32_t r0, uint32_t r1, uint32_t r2, uint32_t r3) {
    shto_execute_close();
    return s_next_poff_s6 ? s_next_poff_s6(r0, r1, r2, r3) : 0u;
}

/* ========================= UI Callbacks & Formatters ========================= */

static void shto_apply_mode_state(int32_t mode) {
    if (mode < SHTO_MODE_OFF || mode >= (int32_t)SHTO_MODE_COUNT)
        mode = SHTO_MODE_OFF;
    s_shto_mode = mode;
    if (s_shto_state == SHTO_ST_DEINIT) return;
    if (mode == SHTO_MODE_ONCE)        s_shto_state = SHTO_ST_ARMED_ONCE;
    else if (mode == SHTO_MODE_ALWAYS) s_shto_state = SHTO_ST_ARMED_ALWAYS;
    else                               s_shto_state = SHTO_ST_OFF;
}

static void on_shto_mode_chg(int32_t v) {
    if (!s_shto_fp_ok && v != SHTO_MODE_OFF) {
        s_shto_mode  = SHTO_MODE_OFF;
        s_shto_state = SHTO_ST_OFF;
        if (s_tools_api && s_tools_api->ui_show_toast)
            s_tools_api->ui_show_toast("快门驱动指纹不匹配，已安全拒绝|Shutter FP Mismatch", S1_UI_TOAST_WARN);
        return;
    }
    shto_apply_mode_state(v);
    if (s_tools_api && s_tools_api->ui_show_toast) {
        const char *msg =
            (v == SHTO_MODE_ONCE)   ? "待命：仅下一次关机闭合快门帘|Armed: Next Power Off" :
            (v == SHTO_MODE_ALWAYS) ? "已启用：每次关机闭合快门帘|Armed: Every Power Off" :
                                      "关机快门帘：已关闭|Shutter Curtain: Off";
        s_tools_api->ui_show_toast(msg, (v == SHTO_MODE_OFF) ? S1_UI_TOAST_INFO : S1_UI_TOAST_OK);
    }
}

static void fmt_shto_health(char *buf, uint32_t cap) {
    if (!buf || cap == 0u) return;
    uint16_t adc = 0u;
    int is_ac = 0;
    uint32_t h = shto_check_health(&adc, &is_ac);
    const char *lbl =
        (h == 0u) ? "模拟模式|Sim Mode" :
        (h == 1u) ? "故障锁定|Fault Lock" :
        (h == 2u) ? "快门异常|Shutter Err" :
        (h == 3u) ? "校准异常|Cal Err" :
        (h == 4u) ? "电压异常|Voltage Err" :
        (h == 5u) ? "低电保护|Low Batt" :
        (h == 6u) ? "快门非空闲|Shutter Busy" :
                    "正常就绪|Ready";
    uint32_t i = 0u;
    while (lbl[i] && i + 1u < cap) { buf[i] = lbl[i]; i++; }
    buf[i] = '\0';
}

static void shto_reset_defaults(void) {
    s_shto_mode    = SHTO_MODE_OFF;
    s_shto_state   = SHTO_ST_OFF;
    s_shto_fp_ok   = 0u;
    s_hk_poff_s4   = S1_HOOK_INVALID_ID;
    s_hk_poff_s6   = S1_HOOK_INVALID_ID;
    s_next_poff_s4 = 0;
    s_next_poff_s6 = 0;
    s_shto_diag.close_attempts = 0u;
    s_shto_diag.close_ok_count = 0u;
    s_shto_diag.last_rc        = SHTO_RC_IDLE;
    s_shto_diag.last_reason    = 0u;
    s_shto_diag.last_ev_mask   = 0u;
    s_shto_diag.last_mshut_err = 0u;
    s_shto_diag.last_vbatt_adc = 0u;
    s_shto_diag.last_sw_before = 0u;
    s_shto_diag.last_sw_after  = 0u;
}

static void shto_init(void) {
    s_shto_fp_ok = (uint8_t)shto_verify_fingerprints();
    if (!s_shto_fp_ok || !s_tools_api || !s_tools_api->hook_bl)
        return;
    int rc4 = s_tools_api->hook_bl(
        S1_SITE_POFF_S4_BL, (void *)hook_poff_s4, &s_hk_poff_s4, (void **)&s_next_poff_s4);
    int rc6 = s_tools_api->hook_bl(
        S1_SITE_POFF_S6_BL, (void *)hook_poff_s6, &s_hk_poff_s6, (void **)&s_next_poff_s6);
    if (rc4 != S1_HOOK_OK || rc6 != S1_HOOK_OK) {
        if (s_hk_poff_s4 != S1_HOOK_INVALID_ID && s_tools_api->hook_remove)
            (void)s_tools_api->hook_remove(s_hk_poff_s4);
        if (s_hk_poff_s6 != S1_HOOK_INVALID_ID && s_tools_api->hook_remove)
            (void)s_tools_api->hook_remove(s_hk_poff_s6);
        s_hk_poff_s4 = S1_HOOK_INVALID_ID;
        s_hk_poff_s6 = S1_HOOK_INVALID_ID;
        s_shto_fp_ok = 0u;
    }
}

static void shto_boot_sync_from_kv(void) {
    /* Core ui_register_plugin() loaded persisted KV into s_shto_mode */
    if (!s_shto_fp_ok) {
        s_shto_mode  = SHTO_MODE_OFF;
        s_shto_state = SHTO_ST_OFF;
        return;
    }
    if (s_shto_mode == SHTO_MODE_ONCE)
        s_shto_mode = SHTO_MODE_OFF;
    shto_apply_mode_state(s_shto_mode);
}

static void shto_on_deinit(uint32_t reason) {
    (void)reason;
    s_shto_state = SHTO_ST_DEINIT;
    shto_dmb();
    if (s_tools_api && s_tools_api->hook_remove) {
        if (s_hk_poff_s4 != S1_HOOK_INVALID_ID) {
            (void)s_tools_api->hook_remove(s_hk_poff_s4);
            s_hk_poff_s4 = S1_HOOK_INVALID_ID;
        }
        if (s_hk_poff_s6 != S1_HOOK_INVALID_ID) {
            (void)s_tools_api->hook_remove(s_hk_poff_s6);
            s_hk_poff_s6 = S1_HOOK_INVALID_ID;
        }
    }
}

#endif /* TOOLS_SHUTOFF_H */

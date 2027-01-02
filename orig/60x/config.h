///
/// eForth - Configuration and Cross Platform macros
///
#ifndef __EFORTH_SRC_CONFIG_H
#define __EFORTH_SRC_CONFIG_H
#include <cstdint>
///
///@name Conditional compililation options
///@}
#define APP_VERSION     "weForth v6.0"
#define CC_DEBUG        1               /**< debug level 0|1|2      */
#define CASE_SENSITIVE  1               /**< word case sensitive    */
#define USE_FLOAT       0               /**< support floating point */
#define DO_MULTITASK    0               /**< support multitasking   */
#define DO_WASM         __EMSCRIPTEN__  /**< for WASM output        */
#if DO_MULTITASK && !defined(COOP)
#define USE_PTHREAD     1               /**< pthread or cooperative */
#else  // !(DO_MULTITASK && !defined(COOP))
#define USE_PTHREAD     0
#endif // DO_MULTITASK && !defined(COOP)
///@}
///@name Memory block configuation
///@{
#define E4_RS_SZ        48
#define E4_SS_SZ        48
#define E4_DICT_SZ      400
#define E4_PMEM_SZ      (32*1024)
#define E4_VM_POOL_SZ   8               /**< one plus # cors       */
#define E4_PAD_SZ       66              /**< temp pad size         */
#define E4_IBUF_SZ      128             /**< input buffer size     */
#define E4_OBUF_SZ      1024            /**< output buffer size    */
#define USER_AREA       (ALIGN16(E4_VM_POOL_SZ))
///@}
///@name macro to string
#define _MAC2S(x)       #x
#define MAC2S(x)        _MAC2S(x)
#define E4_CONFIG       "TRAMP=" MAC2S(E4_TRAMP) " NOS=" MAC2S(E4_NOS) " RTOP=" MAC2S(E4_RTOP)
///@}
///@name Logical units (instead of physical) for type check and portability
///@{
typedef uint64_t        U64;   ///< unsigned 64-bit integer
typedef uint32_t        U32;   ///< unsigned 32-bit integer
typedef int32_t         S32;   ///< signed 32-bit integer
typedef uint16_t        U16;   ///< unsigned 16-bit integer
typedef uint8_t         U8;    ///< byte, unsigned character
typedef uintptr_t       UFP;   ///< function pointer as integer
typedef uint32_t        IU;    ///< instruction pointer unit

#include <cmath>
#define INT(v)          (static_cast<S32>(v))
#define UINT(v)         (static_cast<U32>(v))

#if USE_FLOAT
typedef double          DU2;
typedef float           DU;
#define DU0             0.0f
#define DU1             1.0f
#define DU_EPS          0.00001f
#define MOD(m,n)        ((DU)fmodf(m,n))
#define ABS(v)          (fabsf(v))
#define ZEQ(v)          (ABS(v) < DU_EPS)
#define EQ(a,b)         (ZEQ((a) - (b)))
#define LT(a,b)         (((a) - (b)) < -DU_EPS)
#define GT(a,b)         (((a) - (b)) > DU_EPS)
#define RND()           (static_cast<float>(rand()) / static_cast<float>(RAND_MAX))
#define MAX(a,b)        (fmaxf(a,b))

#else // !USE_FLOAT
typedef int64_t         DU2;
typedef int32_t         DU;
#define DU0             0
#define DU1             1
#define DU_EPS          0
#define MOD(m,n)        ((m) % (n))
#define ABS(v)          (abs(v))
#define ZEQ(v)          ((v)==DU0)
#define EQ(a,b)         ((a)==(b))
#define LT(a,b)         ((a) < (b))
#define GT(a,b)         ((a) > (b))
#define RND()           (rand())
#define MAX(a,b)        (std::max(a,b))

#endif // USE_FLOAT
///@}
///@name Calling convention of the threaded-code words (see ceforth.h)
///@brief  override with -DE4_TRAMP=.. -DE4_NOS=..
///  E4_TRAMP 0: every word tail-calls the next one (needs sibling-call support)
///              x86, ARM, RISC-V should use this
///           1: every word returns {ip,sp,tos,rp} to a trampoline loop
///              (needed on windowed-ABI Xtensa i.e. ESP32/S2/S3: GCC emits
///               callx8+retw there, so a tail-call chain would overflow the stack)
///  E4_NOS   1: TOS and NOS cached in registers (5 args: vm,ip,sp,tos,nos)
///           0: TOS only                        (4 args: vm,ip,sp,tos)
///              AAPCS (ARM) has only r0-r3, so a 5th arg goes via the stack;
///              the trampoline returns 4 registers, so it has no room for nos.
///  E4_RTOP  1: return-stack pointer travels in a register too (one more argument).
///              x86-64 SysV has 6 arg regs, RISC-V 8,
///           0: ARM only 4, so it won't fit.
///@{
#ifndef E4_TRAMP
  #if defined(__XTENSA__) && defined(__XTENSA_WINDOWED_ABI__)
  #define E4_TRAMP      1
  #else
  #define E4_TRAMP      0
  #endif
#endif // E4_TRAMP

#ifndef E4_NOS
  #if E4_TRAMP || defined(__arm__) || defined(__thumb__)
  #define E4_NOS  0
  #else
  #define E4_NOS  1
  #endif
#endif

#ifndef E4_RTOP
  #if defined(__arm__) || defined(__thumb__)
  #define E4_RTOP 0
  #else
  #define E4_RTOP 1
  #endif
#endif

#if E4_TRAMP && E4_NOS
  #error "E4_TRAMP needs E4_NOS=0"
#endif

#ifndef XT0_U32
  #if __SIZEOF_POINTER__ == 8
  #define XT0_U32  0      /** 64-bit: build with -DXT0_U32=1 -no-pie to fold XT0 */
  #else
  #define XT0_U32  1      /** 32-bit target: pointers are already tokens         */
  #endif
#endif // XT0_U32
#define XT0_MSK  0xFFFFFFFF00000000ULL

#ifndef E4_XT0
  #if !XT0_U32
    #if defined(__aarch64__) || (defined(__clang__) && __has_attribute(preserve_none))
      #define E4_XT0  1   // 8+ register args: ip, sp, tos, nos, rp, vm, xt0 all fit in registers
    #elif defined(__x86_64__) && !defined(_WIN32)
      #define E4_XT0  1   // SysV x86_64 has 6 reg args: trade E4_NOS for xt0 in register
      #undef  E4_NOS
      #define E4_NOS  0
    #else // !defined(__x86_64__) || defined(_WIN32)
      #define E4_XT0  0   // Win64 GCC / other: fall back to Code::XT0 global
    #endif // defined(__aarch64__) || (defined(__clang__) && __has_attribute(preserve_none))
  #else // XT0_U32
    #define E4_XT0    0   // 32-bit or -no-pie: XT0 is constexpr 0, no register needed
  #endif // !XT0_U32
#endif // E4_XT0
///@}
///@name short-hand for parameter listing
///@{
struct VM;

#if defined(__clang__) && __has_attribute(preserve_none) && (defined(__x86_64__) || defined(__aarch64__))
  #define E4_CC       __attribute__((preserve_none))
#else
  #define E4_CC
#endif
///@}
///@name compilation flags for trampoline/tailcall control
///@{
#if E4_NOS
#define NARG      DU tos, DU nos
#define NREF      DU &tos, DU &nos
#define NPAS      tos, nos
#define NPAR      r.tos, r.nos
#else  // E4_NOS
#define NARG      DU tos
#define NREF      DU &tos
#define NPAS      tos
#define NPAR      r.tos
#endif // E4_NOS

#if E4_RTOP
#define ARGS      NARG, DU *rp
#define REFS      NREF, DU *&rp
#define PASS      NPAS, rp
#define PASR      NPAR, r.rp
#else // E4_RTOP
#define ARGS      NARG
#define REFS      NREF
#define PASS      NPAS
#define PASR      NPAR
#endif // E4_RTOP

#if USE_PTHREAD
#define VARGS     NARG, DU *rp, VM &vm
#define VREFS     NREF, DU *&rp, VM &vm
#define VPASS     NPAS, rp, vm
#define VPASR     NPAR, r.rp, vm
#else // USE_PTHREAD
#define VARGS     NARG, DU *rp
#define VREFS     NREF, DU *&rp
#define VPASS     NPAS, rp
#define VPASR     NPAR, r.rp
#endif // USE_PTHREAD

#if E4_XT0
#define XT_ARGS    IU *ip, DU *sp, VARGS, UFP xt0
#define XT_REFS    IU *&ip, DU *&sp, VREFS, UFP xt0
#define XT_PASS    ip, sp, VPASS, xt0
#define XT_RPAS    r.ip, r.sp, VPASR, xt0
#else // E4_XT0
#define XT_ARGS    IU *ip, DU *sp, VARGS
#define XT_REFS    IU *&ip, DU *&sp, VREFS
#define XT_PASS    ip, sp, VPASS
#define XT_PASR    r.ip, r.sp, VPASR
#endif // E4_XT0
///@}
///@name return types for trampoline/tailcall control
///@{
#if E4_TRAMP
#if E4_RTOP
struct  Ret        { IU *ip; DU *sp; DU tos; DU *rp; };
#else  // E4_RTOP
struct  Ret        { IU *ip; DU *sp; DU tos; };
#endif // E4_RTOP
#define XT_RET     Ret
#else // E4_TRAMP
#define XT_RET     void*
#endif // E4_TRAMP
typedef XT_RET     (E4_CC *FPTR)(XT_ARGS); ///< trampoline or tail-call (returns NEXT)
///@}
///@name String comparison
///@{
#if CASE_SENSITIVE
#define STRCMP(a, b)    (strcmp(a, b))
#else // !CASE_SENSITIVE
#include <strings.h>     // strcasecmp
#define STRCMP(a, b)    (strcasecmp(a, b))
#endif // CASE_SENSITIVE
///@}
///@name Inline & Alignment macros
///@{
#include <cstring>
//#pragma GCC optimize("align-functions=4")    // we need fn alignment
#define _INLINE_        __attribute__((always_inline))
#define ALIGN2(sz)      ((sz) + (-(sz) & 0x1))
#define ALIGN4(sz)      ((sz) + (-(sz) & 0x3))
#define ALIGN16(sz)     ((sz) + (-(sz) & 0xf))
#define ALIGN32(sz)     ((sz) + (-(sz) & 0x1f))
#define ALIGN(sz)       ALIGN4(sz)
#define DALIGN(sz)      ALIGN4(sz)
// #define ALIGNAS         alignas(std::hardware_destructive_interference_size) C++17 but didn't work
#define ALIGNAS         alignas(64)
#define STRLEN(s)       (ALIGN(sizeof(U16)+strlen(s)+1))  /** calculate string size with alignment */
///@}
///@name Multi-platform support
///@{
#if (ARDUINO || ESP32)
    #if ARDUINO
        #include <Arduino.h>
        #define  to_string(i)   string(String(i).c_str())
        #define  yield()        delay(1)
    #else  // !ARDUINO
        #include <esp_task_wdt.h>
        #include <esp_timer.h>
        #define  PROGMEM
        #define  millis()       ((U32)(esp_timer_get_time() / 1000LL))
        #define  delay(ms)      vTaskDelay(pdMS_TO_TICKS(ms))
        #define  yield()        vTaskDelay(1)
    #endif // ARDUINO

#elif  DO_WASM
    #include <emscripten.h>
    #define DALIGN(sz)      ALIGN4(sz)
    #define millis()        EM_ASM_INT({ return Date.now(); })
    #define delay(ms)       EM_ASM({                                      \
                                const xhr = new XMLHttpRequest();         \
                                xhr.timeout = 1.1*$0;                     \
                                xhr.open('GET', "/SLEEP?t="+$0, false);   \
                                try { xhr.send(); } catch(e) {}           \
                            }, ms)
/*
    #define delay(ms)       EM_ASM({                                      \
                                const t1 = Date.now() + $0;               \
                                while(Date.now() < t1);                   \
                            }, ms)
    #define delay(ms)       EM_ASM({                                      \
                                const b = wa.memory.buffer;               \
                                const a = new Int32Array(b);              \
                                a[0] = 0;                                 \
                                Atomics.wait(a,0,0,$0);                   \
                                }, ms)
    #define delay(ms)       emscripten_sleep_with_yield(ms)
*/
    #define yield()         /* JS is async */

#else  // !(ARDUINO || ESP32)
    #include <chrono>
    #include <thread>
    #define millis()        chrono::duration_cast<chrono::milliseconds>( \
                            chrono::steady_clock::now().time_since_epoch()).count()
    #define delay(ms)       this_thread::sleep_for(chrono::milliseconds(ms))
    #define yield()         this_thread::yield()
    #define PROGMEM

#endif // (ARDUINO || ESP32)
///@}
///@name Logging support
///@{
#if (ARDUINO || ESP32)
    #define LOG(fmt,...) Serial.printf(fmt, __VA_ARGS__)
    #define ERR(...)     Serial.printf("[ERROR] %s\n", __VA_ARGS__)
#else  // !(ARDUINO || ESP32)
    #define LOG(fmt,...) printf(fmt, __VA_ARGS__)
    #define ERR(...)     printf("[ERROR] %s\n", __VA_ARGS__)
#endif // (ARDUINO || ESP32)

#if CC_DEBUG > 1
#if ARDUINO
    #define DEBUG(fmt,...) Serial.print(fmt, __VA_ARGS__)
#else  // !ARUINO
    #define DEBUG(fmt,...) printf(fmt, __VA_ARGS__)
#endif // ARDUINO
#else  // CC_DEBUG > 1
#define DEBUG(fmt,...)
#endif // CC_DEBUG > 1

#if DO_MULTITASK
#if CC_DEBUG
#include <stdarg.h>

#if ARDUINO
#define VM_HDR(vm, fmt, ...)                  \
    printf("%02d.%d" fmt,                     \
           (vm)->id, (vm)->state, ##__VA_ARGS__)
#define VM_TLR(vm, fmt, ...)                  \
    printf(fmt, ##__VA_ARGS__)

#else // !ARDUINO
#define VM_HDR(vm, fmt, ...)                  \
    printf("\e[%dm%02d.%d" fmt "\e[0m",       \
           ((vm)->id&7) ? 38-((vm)->id&7) : 37, (vm)->id, (vm)->state, ##__VA_ARGS__)
#define VM_TLR(vm, fmt, ...)                  \
    printf("\e[%dm" fmt "\e[0m\n",            \
           ((vm)->id&7) ? 38-((vm)->id&7) : 37, ##__VA_ARGS__)
#endif // ARDUINO
#define VM_LOG(vm, fmt, ...)                  \
    VM_HDR(vm, fmt, ##__VA_ARGS__);           \
    printf("\n")

#else  // !CC_DEBUG
#define VM_HDR
#define VM_TLR
#define VM_LOG

#endif // CC_DEBUG

#else  // !DO_MULTITASK
#define VM_HDR(vm, fmt, ...)
#define VM_TLR(vm, fmt, ...)
#define VM_LOG(vm, fmt, ...)
#endif // DO_MULTITASK
///@}
#endif // __EFORTH_SRC_CONFIG_H

#ifndef __EFORTH_SRC_CODE_H
#define __EFORTH_SRC_CODE_H
#include "config.h"
///
///@name Code flag masking options
///@{
#define UDF_ATTR   0x0001   /** user defined word    */
#define IMM_ATTR   0x0002   /** immediate word       */
#define EXT_FLAG   0x8000   /** prim/xt/pfa selector */
#define UDF_DICT   0x8000   /** user defined word    */
///@}
///@name Forth 32-bit/64-bit token unpacking (cross-bit portability)
///@{
#if XT0_U32
  #define NEXT_FP  ((FPTR)(UFP)(*ip++))
  #define ADDR(t)  ((UFP)(IU)(t))                 /**< 32-bit token => address (the only place XT0 appears) */
#elif E4_XT0
  #define NEXT_FP  ((FPTR)(xt0 | (UFP)(*ip++)))
  #define ADDR(t)  (xt0 | (UFP)(IU)(t))
#else // !E4_XT0
  #define NEXT_FP  ((FPTR)(Code::XT0 | (UFP)(*ip++)))
  #define ADDR(t)  (Code::XT0 | (UFP)(IU)(t))
#endif // XT0_U32
///@}
///@name Code class
///@brief - basic struct of dictionary entries
///
///  1. name is the pointer to word name string
///  2. xt   is the pointer to lambda function
///  3. pfa  takes 16-bit, max 64K range
///  4. attr[LSB]  : user defined flag (i.e. colon word)
///  5. attr[LSB+1]: immediate flag
///
///  Note: attr can union with xt/pfa, maskign required,
///        breaks C++ constexpr compilation rule
///
///  Code class on 64-bit systems (expand pfa to 32-bit possible)
///  +-------------------+-------------------+-------+
///  |    *name          |        xt         |  attr |
///  +-------------------+----------+--------+-------+
///                      |    pfa   |xxxxxxxx|
///                      +----------+--------+
///
///  Code class on 32-bit system
///  +---------+---------+--------+
///  |  *name  |   xt    |  attr  |
///  +---------+---------+--------+
///            |   pfa   |
///            +---------+
///@{
/// @brief Unified Function Pointer signature for the Direct-Threaded Continuation Trampoline
/// @param vm Context reference tracking task-isolated persistent structures
/// @param ip Instruction pointer passed by reference to allow inline branches and nesting jumps
/// @param Stk Localized register pack
struct Code {
#if XT0_U32
    static constexpr UFP XT0 = 0;   ///< all code & pmem below 4GB (-no-pie, or 32-bit target): folds away
#else
    static UFP XT0;                 ///< function pointer base, set at run time (PIE builds)
#endif
    const char *name = 0;   ///< name field
    union {                 ///< either a primitive or colon word
        FPTR xt = 0;        ///< lambda pointer or offset to pmem space (4-byte align)
        UFP  pfa;           ///< user defined word offset
    };
    U8 attr = 0;            ///< only 2 LSBs used (can steal from xt/pfa)

#if __SIZEOF_POINTER__ == 8
    static IU Token(void *fp) _INLINE_ { return (IU)((UFP)fp & 0xFFFFFFFF); }
#else
    static IU Token(void *fp) _INLINE_ { return (IU)((UFP)fp); }
#endif
    ///
    ///> constructors for built-in, and colon words
    ///
    constexpr Code(const char *n, FPTR f, U8 a=0) : name(n), xt(f), attr(a) {}        ///< built-in
    bool is_imm() const _INLINE_ { return attr & IMM_ATTR;    }
    bool is_udf() const _INLINE_ { return attr & UDF_ATTR;    }
    void imm()    _INLINE_ { attr |= IMM_ATTR;          }
};
///@}
#endif // __EFORTH_SRC_CODE_H


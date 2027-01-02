#ifndef __EFORTH_SRC_CEFORTH_H
#define __EFORTH_SRC_CEFORTH_H
#include <stdio.h>
#include <iostream>
#include <cinttypes>    // PRIX64
#include "vm.h"         // virtual machine
#include "code.h"       // class to hold dictionary entry

using namespace std;

#if !USE_PTHREAD
extern  VM       _vm0;                      ///< defined in task.cpp
#define vm       _vm0                       /** statically allocated */
#endif // !USE_PTHREAD
///
///@name data stack access macros
///@{
#define SS        (vm.ss.v)
#define RS        (vm.rs.v)
#define SP        (vm.ss.idx)
#define RP        (vm.rs.idx)
#define IP        (vm.ip)
#define PIC(n)    (sp[-(n)])
#define TOS       (PIC(1))                 /**< top of stack (memory shadow slot)       */
#define NOS       (PIC(2))                 /**< next of stack                           */
#define DEPTH     ((int)(sp - SS))         /**< number of items on stack                */
///@}
///@name return stack access macros
///@{
#if E4_RTOP                                /** return stack pointer cached in a register  */
#define RPUSH(x)   (*rp++ = (x))
#define RPOP()     (*--rp)
#define RPIC(n)    (rp[-(n)])
#define RTOP       (RPIC(1))
#define RDROP(n)   (rp -= (n))
#define RDEPTH     ((int)(rp - RS))
#define RRESET()   (rp = RS)
#define RSPILL()   (RP = rp - RS)          /** register => vm, before leaving the register world */
#define RRELOAD()  (rp = RS + RP)          /** vm => register */
#else // E4_RTOP                           /** RS/RP live in the VM struct (memory)       */
#define RPUSH(x)   (RS[RP++] = (x))
#define RPOP()     (RS[--RP])
#define RPIC(n)    (RS[RP-(n)])
#define RTOP       (RPIC(1))
#define RDROP(n)   (RP -= (n))
#define RDEPTH     (RP)
#define RRESET()   (RP = 0)
#define RSPILL()
#define RRELOAD()
#endif // E4_RTOP
///@}
///@name register spill/reload macro (for tail-call optimization)
///@brief 
///   Register window <=> memory sync. Use around any call that reads or
///   writes this VM's stack through memory (include, tasking, ...).
///@{
#define POP()    ({ DU _rst = tos; tos = nos; FILL(); _rst; })
#define POPI()   (UINT(POP()))
#if E4_NOS
#define FILL()   ({ sp--; nos = NOS; })
#define PUSH(v)  ({ NOS = nos; nos = tos; tos = (DU)(v); sp++; })
#define SPILL()  ({ SP = sp - SS; RSPILL();  TOS = tos; NOS = nos; }) /**< registers => memory  */
#define RELOAD() ({ sp = SS + SP; RRELOAD(); tos = TOS; nos = NOS; }) /**< memory => registers  */
#else  // E4_NOS
#define nos      (sp[-2])                                             /**< TOS-only cache: NOS stays in memory     */
#define FILL()   ({ sp--; })
#define PUSH(v)  ({ DU _v = (DU)(v); TOS = tos; tos = _v; sp++; })
#define SPILL()  ({ SP = sp - SS; RSPILL();  TOS = tos; })            /**< registers => memory  */
#define RELOAD() ({ sp = SS + SP; RRELOAD(); tos = TOS; })            /**< memory => registers  */
#endif // E4_NOS
///@}
///@name Dictionary Compiler macros
///@note - a lambda without capture can degenerate into a function pointer
///@{
constexpr Code rom_code(const char *name, FPTR fp, U8 im) {
    return { name, fp, im }; /// => Code(name, fp, im);
}
// External hardware dictionary configuration registers
extern const Code g_rom[] PROGMEM;
extern const int  g_romsz;
extern       U8   *MEM0;
extern       List<Code*, E4_DICT_SZ> dict;
extern       List<U8,    0>          pmem;

#define CODE(n, g) \
    rom_code(n, [](XT_ARGS) E4_CC _INLINE_ -> XT_RET { g; NEXT(); }, (U8)0)
#define IMMD(n, g) \
    rom_code(n, [](XT_ARGS) E4_CC _INLINE_ -> XT_RET { g; NEXT(); }, (U8)IMM_ATTR)
#if E4_TRAMP
  #define NEXT()   ({ return Ret{ ip, sp, PASS }; })
#else // !E4_TRAMP
  #define NEXT()   ({ FPTR fp = NEXT_FP; return fp(XT_PASS); })
#endif // !E4_TRAMP
///@}
///@name System interface
///@{
void forth_init();
void forth_teardown();
void forth_core(VM &vm, const char *idiom);
int  forth_vm(const char *cmd, void(*hook)(int, const char*)=nullptr);
int  forth_include(const char *fn);       /// load external Forth script
void outer(istream &in);                  ///< Forth outer loop
///@}
///@name Compiler Engine methods
///@{
void add_iu(IU i);
void add_du(DU v);
void add_w(const Code *w);
int  add_str(const char *s);
void add_xt(const char *name);
void colon(const char *name);
///@}
///@name Inner-interpreter methods
void nest(VM &vm);
void CALL(VM &vm, const Code &c);
///@}
///@name Dictionary Search methods
///@{
inline const Code *get_word(IU w);
const Code *find(const char *s);
///@}
///@name IO functions
///{@
typedef enum { CR=0, DOT, UDOT, EMIT, SPCS } io_op;

bool io_rx_ready();
int  io_rx_get();
bool io_rx_eof();
int  io_tx_free();

void fin_setup(const char *line);
void fout_setup(void (*hook)(int, const char*));
void io_attach(VM &vm);                                  ///< swap a VM's input cursor in
void io_detach(VM &vm);                                  ///< park it again, flush output
void fin_drop();                                         ///< discard rest of current input line
bool handle_idle();                                      ///< if Forth core idling

const char *scan(char c, char *buf, int max=E4_PAD_SZ);  ///< scan input stream for a given char
const char *word(char *buf, int max=E4_PAD_SZ);          ///< get next idiom
int  fetch(char *buf, int max=E4_IBUF_SZ);               ///< read input stream into buffer
char key(void);                                          ///< read key from console
void load(VM &vm, const char* fn);                       ///< load external Forth script
void spaces(int n);                                      ///< show spaces
void dot(io_op op, DU v=DU0, int base=10);               ///< print literals
void dotr(int w, DU v, int base=10, bool u=false);       ///< print fixed width literals
void pstr(const char *str, io_op op=SPCS);               ///< print string
///@}
///@name Debug functions
///@{
const Code *tok2code(IU tok);             ///< get Code pointer from given token/address
void ss_dump(VM &vm);                     ///< show data stack content
void see(IU pfa, int base);               ///< disassemble user defined word
void words();                             ///< list dictionary words
void dict_dump();                         ///< dump dictionary
void mem_dump(U32 addr, IU sz, int base); ///< dump memory frm addr...addr+sz
void mem_stat();                          ///< display memory statistics
///@}
///@name Native API interface
///@{
void native_api(VM &vm, const char* fmt, void(*callback)(void *msg));
///@}
#endif // __EFORTH_SRC_CEFORTH_H

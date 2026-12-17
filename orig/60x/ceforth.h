#ifndef __EFORTH_SRC_CEFORTH_H
#define __EFORTH_SRC_CEFORTH_H
#include <stdio.h>
#include <stdint.h>     // uintxx_t
#include "config.h"     // configuation and cross-platform support

#ifndef XT0_U32
  #if __SIZEOF_POINTER__ == 8
  #define XT0_U32  0      /** 64-bit: build with -DXT0_U32=1 -no-pie to fold XT0 */
  #else
  #define XT0_U32  1      /** 32-bit target: pointers are already tokens         */
  #endif
#endif // XT0_U32
#define XT0_MSK  0xFFFFFFFF00000000ULL

using namespace std;
///
/// array class template (so we don't have dependency on C++ STL)
/// Note:
///   * using decorator pattern
///   * this is similar to vector class but much simplified
///
template<class T, int N=0>
struct List {
    T   *v;             ///< fixed-size array storage (v[-2], v[-1] are guard cells)
    T   *raw = 0;       ///< actual allocation
    int idx  = 0;       ///< current index of array
    int max  = 0;       ///< high watermark for debugging
    int ro   = 0;       ///< readonly index

    static constexpr int guard(int min=2) {          /// minimum of 2 guard cells, but pad extra if needed to reach a 4-byte boundary
        if (N == 0) return 0;                        /// * no padding needed
        int off = (min * sizeof(T)) % 4;             /// * byte offset if we have 2 cells only
        return off ? min + (4 - off) / sizeof(T) : min;  /// * adjust padding needed
    }
    static constexpr int G = guard(2);               /// clang has to give default value i.e. (2) 
    
    List()  {
        raw = N ? new T[N + G]{} : 0;                ///< 2 guard cells below v[0] for register-window spills
        if (N && !raw) ERR("List allot failed");
        v = raw ? raw + G : 0;
    }
    ~List() {
        clear(ro);
        if (raw) delete[] raw;                       ///< free container
    }              
    List &operator=(T *a) _INLINE_ {
        if (raw) delete[] raw;
        v = a; raw = 0; return *this;                ///< raw = 0 (non-owning)
    }
    T    &operator[](int i) _INLINE_ { return i < 0 ? v[idx + i] : v[i]; }
    void readonly_below(int i) { ro = i; }

    T pop()     _INLINE_ { return v[--idx]; }
    T push(T t) _INLINE_ { return v[idx++] = t; }    ///< deep copy element
    
    void push(T *a, int n) _INLINE_ { for (int i=0; i<n; i++) push(*(a+i)); }
    void merge(List& a)    _INLINE_ { for (int i=0; i<a.idx; i++) push(a[i]); }
    void clear(int tgt = 0) {
        int mx = (tgt > ro) ? tgt : ro;
        if constexpr (std::is_pointer<T>::value) {
            for (int i = mx; i < idx; i++) { if (v[i]) delete v[i]; }
        }
        idx = mx;
    }
};
///====================================================================
///
///> VM context (single task)
///
#if DO_MULTITASK
#if (ARDUINO || ESP32)
#define  E4_FREERTOS  1
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
typedef  SemaphoreHandle_t     R_MUTEX;

#else // !(ARDUINO || ESP32): x86, ARM Linux, macOS...
#define  E4_FREERTOS  0
#include <mutex>
#include <condition_variable>
typedef  recursive_timed_mutex R_MUTEX;
typedef  mutex                 MUTEX;
typedef  condition_variable    COND_VAR;

#endif // (ARDUINO || ESP32)
#endif // DO_MULTITASK

///
///> VM state machine (one machine; forth_run()'s RUN_* result is just this state seen after a slice)
///
///   STOP   slot free, or a task that finished
///   HOLD   not runnable now: created-not-started (wake==0), sleeping until wake (wake!=0), or waiting for a message
///   QUERY  shell/session idle, input consumed, waiting for the next line
///   NEST   runnable, paused inside a word: ip is valid and can be resumed
///   RUN    a slice is executing right now (set by launch(), left by doSTOP/doPAUSE)
///
///   STOP -> HOLD    task created / session opened
///   HOLD -> NEST    start, wake time due, message arrived      (pthread: HOLD -> RUN when a thread picks it up)
///   QUERY/NEST -> RUN  slice begins
///   RUN -> NEST     pause            RUN -> HOLD   ms, recv
///   RUN -> QUERY    word/line done (SHELL, SESSION)            RUN -> STOP   word done (TASK)
///
///   What a VM *is* never changes the machine: it is vm.kind, set once at creation.
///   'bye' ends the VM's run: a shell is left in STOP (forth_vm reports it), a task finishes, a session ends its word.
///
typedef enum { STOP=0, HOLD, QUERY, NEST, RUN } vm_state;
typedef enum { K_TASK=0, K_SHELL, K_SESSION }   vm_kind;   ///< K_SHELL: vm 0, K_SESSION: web session, K_TASK: the rest

struct ALIGNAS VM {
    List<DU, E4_SS_SZ> ss;         ///< parameter stack
    List<DU, E4_RS_SZ> rs;         ///< parameter stack
    char     pad[E4_PAD_SZ];       ///< temp pad buffer

    IU       id      = 0;          ///< vm id
    IU       *ip     = NULL;       ///< instruction pointer

    vm_state state   = STOP;       ///< VM status
    IU       base    = 0;          ///< numeric radix (a pointer)
    bool     compile = false;      ///< compiler flag
    vm_kind  kind    = K_TASK;     ///< what this VM is (set once, never used as state)

#if DO_MULTITASK
    int      wake    = 0;          ///< ms timestamp to wake at (0 = not sleeping)
    void reset(IU ip, vm_state st);///< reset a VM user variables
    
#if USE_PTHREAD
    static int      NCORE;         ///< number of hardware cores
    static MUTEX    io;            ///< mutex for io access
    static MUTEX    tsk;           ///< mutex for tasker
    static COND_VAR cv_io;         ///< io control
    static COND_VAR cv_tsk;        ///< tasker control
    static bool     io_busy;
    ///
    /// task life cycle methods
    ///
    void join(int tid);            ///< wait for the given task to end
    void stop();                   ///< stop VM
    ///
    /// messaging interface
    ///
    void send(int tid, int n);     ///< send onto destination VM's stack (blocking, wait for receiver availabe)
    void recv();                   ///< receive data from any sending VM's stack (blocking, wait for sender's message)
    void bcast(int n);             ///< broadcast to all receivers
    void pull(int tid, int n);     ///< pull n items from the stack of a stopped task
    ///
    /// IO interface
    ///
    void io_lock();                ///< lock IO
    void io_unlock();              ///< unlock IO
    
#else // !USE_PTHREAD
    IU          sid     = 0;       ///< owning session id (0 = none)
    int         fb      = 0;       ///< output chunks sent for the current line
    const char *tib     = NULL;    ///< input cursor, parked here while swapped out
    char       *tbuf    = NULL;    ///< owned copy of the current line
    U32         key     = 0;       ///< owner: browser-tab id (0 = none)
    U32         last    = 0;       ///< millis() of last release, for LRU eviction
    bool        busy    = false;   ///< a request is in flight on this VM
    U32         spin    = 0;
    
#endif // USER_PTHREAD
#endif // DO_MULTITASK
};
#define VM_IDLE(vm) ((vm).state = ((vm).kind == K_TASK) ? STOP : QUERY)  /** end of a run: task frees its slot, shells go idle */
///@name data stack access macros
///@{
#define SS        (vm.ss.v)
#define RS        (vm.rs.v)
#define SP        (vm.ss.idx)
#define RP        (vm.rs.idx)
#define IP        (vm.ip)
#define TOS       (sp[-1])                 /**< top of stack (memory shadow slot)       */
#define NOS       (sp[-2])                 /**< next of stack                           */
#define OS3       (sp[-3])                 /**< 3rd of stack in memory                  */
#define OS4       (sp[-4])                 /**< 4th of stack in memory                  */
#define DEPTH     ((int)(sp - SS))         /**< number of items on stack                */
///@}
///@name return stack access macros
///@{
#if E4_RTOP                                /** return stack pointer cached in a register  */
#define RPUSH(x)   (*rp++ = (x))
#define RPOP()     (*--rp)
#define RTOP       (rp[-1])
#define RTOP2      (rp[-2])
#define RDROP(n)   (rp -= (n))
#define RDEPTH     ((int)(rp - RS))
#define RRESET()   (rp = RS)
#define RSPILL()   (RP = rp - RS)          /** register => vm, before leaving the register world */
#define RRELOAD()  (rp = RS + RP)          /** vm => register */
#else // E4_RTOP                           /** RS/RP live in the VM struct (memory)       */
#define RPUSH(x)   (RS[RP++] = (x))
#define RPOP()     (RS[--RP])
#define RTOP       (RS[RP-1])
#define RTOP2      (RS[RP-2])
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
typedef XT_RET     (*FPTR)(IU *ip, DU *sp, ARGS, VM &vm); ///< trampoline or tail-call (returns NEXT)
///@}
///@name Code flag masking options
///@{
#define UDF_ATTR   0x0001   /** user defined word    */
#define IMM_ATTR   0x0002   /** immediate word       */
#define EXT_FLAG   0x8000   /** prim/xt/pfa selector */
#define UDF_DICT   0x8000   /** user defined word    */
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
///@name Dictionary Compiler macros
///@note - a lambda without capture can degenerate into a function pointer
///@{
constexpr Code rom_code(const char *name, FPTR fp, U8 im) {
    return { name, fp, im }; // Code(name, fp, im);
}

// External hardware dictionary configuration registers
extern const Code g_rom[] PROGMEM;
extern const int  g_romsz;
extern       U8   *MEM0;
extern       List<Code*, E4_DICT_SZ> dict;
extern       List<U8,    0>          pmem;
///@}
// =====================================================================
// 2. High-Performance Token Unpacking Profile (Cross-Bit Portability)
// =====================================================================
///@name lambda-based Forth NEXT implementation
///@{
#if XT0_U32
#define NEXT_FP  ((FPTR)(UFP)(*ip++))
#else  // !XT0_U32
#define NEXT_FP  ((FPTR)(Code::XT0 | (UFP)*ip++))
#endif // XT0_U32
#if E4_TRAMP
#define NEXT()   ({ return Ret{ ip, sp, PASS }; })             /** back to trampoline */
#else  // !E4_TRAMP
#define NEXT()   ({ FPTR fp = NEXT_FP; return fp(XT_PASS); })  /** true tail call */
#endif // E4_TRAMP

#define CODE(n, g)                                              \
    rom_code(n, [](XT_ARGS)                                     \
        _INLINE_ -> XT_RET{ g; NEXT(); }, (U8)0)
#define IMMD(n, g)                                              \
    rom_code(n, [](XT_ARGS)                                     \
        _INLINE_ -> XT_RET{ g; NEXT(); }, (U8)IMM_ATTR)
///@}
///@name Multitasking support
///@{
VM&  vm_get(int id=0);                    ///< get a VM with given id
void uvar_init();                         ///< setup user area

#if DO_MULTITASK
void vm_pool_init();                      ///< initialize thread pool
void vm_pool_stop();                      ///< stop thread pool

int  task_create(IU pfa);                 ///< create a VM starting on pfa
void task_start(int tid);                 ///< start a task with given task/VM id
int  task_state(int tid);                 ///< return the state of a task
void task_status();
bool task_pause(int ms=0);                ///< pause current task (returns if any task ran)
#if USE_PTHREAD
#define FORTH_LOCK()
#define FORTH_UNLOCK(f)

#else // !USE_PTHREAD
bool    forth_lock(int ms);                 ///< engine lock (recursive), ms<0 = wait forever
void    forth_unlock(bool vm0=false);
#define FORTH_LOCK()     forth_lock(-1)
#define FORTH_UNLOCK(f)  forth_unlock(f)
#endif  // USE_PTHREAD

#else   // !DO_MULTITASK
#define vm_pool_init()
#define vm_pool_stop()
#define FORTH_LOCK()
#define FORTH_UNLOCK(f)

#endif // DO_MULTITASK
///@}
///@name System interface
///@{
void forth_init();
void forth_teardown();
void forth_core(VM &vm, const char *idiom);
int  forth_vm(const char *cmd, void(*hook)(int, const char*)=nullptr);
void forth_include(const char *fn);       /// load external Forth script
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
///@name Javascript interface
///@{
void native_api(VM &vm);
///@}
#endif // __EFORTH_SRC_CEFORTH_H

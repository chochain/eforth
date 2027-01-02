///
/// @file
/// @brief eForth implemented in 100% C/C++ for portability and education
///
#include "ceforth.h"
///====================================================================
///
///> Global memory blocks
///
/// Note:
///   1.By separating pmem from dictionary,
///   * it makes dictionary uniform size which eliminates the need for link field
///   * however, it requires array size tuning manually
///   2.Using 16-bit xt offset in parameter field (instead of full 32 or 64 bits),
///   * it unified xt/pfa parameter storage and use the LSB for id flag
///   * that compacts memory usage while avoiding the double lookup of
///   * token threaded indexing.
///   * However, it limits function pointer spread within range of 64KB
///   3.For ease of byte counting, U8* is used for pmem instead of U16*.
///   * this makes IP increment by 2 instead of word size.
///   * If needed, it can be readjusted.
///
///> Dictionary structure (N=E4_DICT_SZ in config.h)
///     dict[0].xt ---------> pointer to build-in word lambda[0]
///     dict[1].xt ---------> pointer to built-in word lambda[1]
///     ...
///     dict[N-1].xt -------> pointer to last built-in word lambda[N-1]
///
///> Parameter memory structure (memory block=E4_PMEM_SZ in config.h)
///     dict[N].xt ----+ user defined colon word)    dict[N+1].xt------+
///                    |                                               |
///     +--MEM0        v                                               v
///     +--------------+--------+--------+-----+------+----------------+-----
///     | str nameN \0 |  parm1 |  parm2 | ... | ffff | str nameN+1 \0 | ...
///     +--------------+--------+--------+-----+------+----------------+-----
///     ^              ^        ^        ^     ^      ^
///     | strlen+1     | 2-byte | 2-byte |     |      |
///     +--------------+--------+--------+-----+------+---- 2-byte aligned
///
List<Code*, E4_DICT_SZ> dict;      ///< dictionary
List<U8,    0>          pmem;      ///< parameter memory (for colon definitions)
U8                      *MEM0;     ///< base of parameter memory block
alignas(16) static U8 _pmem_buf[E4_PMEM_SZ]; ///< static to ensure alignment
///
///> Macros to abstract dict and pmem physical implementation
///  Note:
///    so we can change pmem implementation anytime without affecting opcodes defined below
///@name Direct array-index tracking mappings
///@{
#define HERE      (pmem.idx)                       /**< current parameter memory index          */
#define HERE_PTR  ((IU*)&pmem[HERE])
#define HERE_TGT  (TOK(HERE_PTR))                  /**< token (pointer) of current pmem position */
///
/// Two address spaces, never mixed:
///   code addresses  - absolute 32-bit tokens, stored in threaded code and on the
///                     return stack (primitives, branch targets, colon bodies, ip)
///   data addresses  - byte offsets from pmem[0] (=MEM0); this is what a Forth
///                     program sees on the data stack (here, base, variable, ' ...)
///
#define XT(t)     ((IU*)ADDR(t))                    /**< code token => threaded-code pointer   */
#define MEM(a)    ((U8*)(MEM0 + UINT(a)))           /**< data address (offset) => byte pointer */
#define OFF(p)    ((IU)((U8*)(p) - MEM0))           /**< pointer => data address (offset)      */
#define CELL(a)   (*(DU*)MEM(a))                    /**< data cell (DU)                        */
#define ICELL(a)  (*(IU*)MEM(a))                    /**< data cell (IU), e.g. branch operand   */
#define BASE      (MEM(vm.base))                    /**< pointer to radix byte in VM user area */
#define JMP()     ip = XT(*ip)                      /**< set IP to target address              */
#define SETJMP()  add_iu(TOK(MEM(POPI())))          /**< data address => branch-target token   */
#define SCAN(c)   (scan(c, vm.pad, E4_PAD_SZ))
#define WORD()    (word(vm.pad, E4_PAD_SZ))
#define TOK(p)    ((IU)Code::Token((void*)(p)))     /**< address => 32-bit token               */
///@}
///====================================================================
///@name Colon word compiler
///@brief
///    * we separate dict and pmem space to make word uniform in size
///    * if they are combined then can behaves similar to classic Forth
///    * with an addition link field added.
///@{
void add_iu(IU i) { pmem.push((U8*)&i, sizeof(IU)); }  ///< add an instruction into pmem
void add_du(DU v) { pmem.push((U8*)&v, sizeof(DU)); }  ///< add a cell into pmem
void add_w(const Code *c) {
    DEBUG("add_w(%08zx) => %08zx << %08x:%s\n", (UFP)c, (UFP)HERE_PTR, TOK(c->xt), c->name);
    // Compile the target body memory address pointer as a 32-bit data payload block
    if (c->is_udf()) add_xt("_:");   /// doLIST
    add_iu(TOK(c->xt));
}
int  add_str(const char *s) {        ///< add a string to pmem
    U16 len = (U16)strlen(s);
    int bsz = sizeof(U16) + len + 1; ///< 16-bit len + string + '\0'
    int asz = ALIGN(bsz);            ///> string length, aligned

    pmem.push((U8*)&len, sizeof(U16));
    pmem.push((U8*)s, len);          /// * add string

    for (int i = bsz-1; i < asz; i++) pmem.push((U8)0);  /// * '\0' padding
    return asz;
}
void add_xt(const char *name) {
    const Code *w = find(name);
    add_w(w);
}
void colon(const char *name) {
    char *nfa = (char*)&pmem[HERE];  ///> current pmem pointer
    int  sz   = strlen(name) + 1;
    DEBUG("colon %08zx:%04x, sz=%d", (UFP)nfa, HERE, sz);
    pmem.push((U8*)name, ALIGN(sz));

    Code *c = new Code(nfa, (FPTR)HERE_PTR, (U8)UDF_ATTR);
    dict.push(c);                   ///> deep copy Code struct into dictionary
    DEBUG(" => %08zx:%04x dict.idx=%d '%s'\n", (UFP)HERE_PTR, HERE, dict.idx, nfa);
}
///@}
///@name Dictionary search functions - can be adapted for ROM+RAM
///@{
///
const Code *find(const char *s) {
    const Code *w = NULL;
    int i;
    for (i = dict.idx - 1; dict.idx && !w && i >= 0; --i) {
        if (STRCMP(s, dict[i]->name)==0) w = dict[i];
    }
    for (i = g_romsz - 1; !w && i > 0; --i) {
        if (STRCMP(s, g_rom[i].name)==0) w = &g_rom[i];
    }
    if (w) {
        DEBUG("find(%s) => %s[%d]:%08zx attr=%d %s\n",
            s, w->is_udf() ? "dict" : "g_rom", i, (UFP)w->xt, w->attr, w->name);
    }
    else DEBUG("find(%s) => %s\n", s, "N/A");
    
    return w;
}
///@}
///====================================================================
///
///> macros to reduce function verbosity
///
#define BOOL(f)  ((f)?-1:0)               /**< Forth boolean representation */
#define ALU(op)  ({ tos = nos op tos; FILL(); })
#define UALU(op) ({ tos = UINT(nos) op UINT(tos); FILL(); })
#define CMP(op)  ({ tos = BOOL(op(nos, tos)); FILL(); })
#define UCMP(op) ({ tos = BOOL(op(UINT(nos), UINT(tos))); FILL(); })

int def_word(const char* name) {    ///< display if redefined
    if (name[0]=='\0') {            /// * missing name?
        pstr(" name?", CR); return 0;
    }
    if (find(name)) {               /// * word redefined?
        pstr(name); pstr(" reDef? ", CR);
    }
    colon(name);                    /// * create a colon word
    return 1;                       /// * created OK
}
void s_quote(XT_REFS, bool dotq=false) {
    const char *s = SCAN('"')+1;    ///> string skip first blank
    if (vm.compile) {
        add_xt(dotq ? "_dotq" : "_str"); 
        add_str(s);                 ///> 16-bit len, byte0, byte1, byte2, ..., byteN, '\0'
    }
    else {                          ///> use PAD ad TEMP storage
        IU h0  = HERE;              ///> keep current memory addr
        DU len = add_str(s);        ///> write string to PAD
        char *str = (char*)&pmem[h0] + sizeof(U16);
        if (dotq) pstr(str);
        else {
            PUSH((DU)OFF(str));     ///> addr, len
            PUSH(len);
        }
        HERE = h0;                  ///> restore memory addr
    }
}
///====================================================================
///
///> Forth inner interpreter (handles a colon word)
///  Note: on performance
///  1. C call/return carry stackframe overhead vs NEXT threading in assembly
///  2. Use of IP=0 for depth control, instead of WP by Dr. Ting,
///     speeds up 8% vs recursive calls.
///  3. Computed-goto entire dict runs 15% faster, but
///     needs long macros (for enum) and extra memory.
///     3.1 Use of just one cached _NXT address for loop speeds up 10% on AMD but
///         5% slower on ESP32. Probably due to shallow pipeline.
///     3.2 Elect 16 primitive opcodes for nest() switch dispatch speeds up 15%.
///         About 60% total time spent in nest() loop, now.
///     3.3 Computed-goto 16 elected opcode slows about 2% (lost the gain of 3.2).
///  4. Use local stack speeds up 10%, but needs allot 4*64 bytes extra
///  5. Extra vm& passing for multitasking performs about the same. x86 uses EAX.
///  6. 32-bit Param struct simplify bit masking.
///     6.1. However, nesting 32-bit is 25% slower than the 16-bit version.
///          Hotspot on Param* fetch. (Ir/Dr 6/3=>24/9 with valgrind).
///          Other being about the same.
///     6.2  benchmark 32-bit nest() on Param ix <= MEM(IP), by valgrind/cachegrind
///          * 32-bit Param hardcopy  Ir/Dr = 3.8M/1.1M (930ms)
///          * 32-bit Param pointer   Ir/Dr = 3.2M/0.9M (899ms)
///          * 32-bit Param ref       Ir/Dr = 3.1M/0.8M (843ms)
///
#define SYNC(g) SPILL(); { g; } RELOAD()

E4_CC XT_RET doSTOP(XT_ARGS) {
    if (vm.state == RUN) VM_IDLE(vm); /// * RUN -> QUERY (shell/session) or STOP (task)
#if E4_TRAMP
    IP = 0;                           /// * vm.IP = 0 stops the VM
    return Ret{ 0, sp, PASS };        /// * ip==0 ends the trampoline
#else  // !E4_TRAMP
    // Commit current register window variables back to permanent storage on exit
    IP  = ip;
    SP  = sp - SS;
    TOS = tos;
#if E4_NOS
    NOS = nos;
#endif // E4_NOS
#if E4_RTOP
    RP  = rp - RS;
#endif // E4_RTOP
    return NULL;
    
#endif // E4_TRAMP
}
IU gStop[] = { TOK(doSTOP) };         ///< tempoline sentinal

#if DO_MULTITASK
E4_CC XT_RET doPAUSE(XT_ARGS) {
    vm.state = vm.wake ? HOLD : NEST; /// * RUN -> HOLD (ms) or NEST (pause)
#if E4_TRAMP
    IP = ip;                          /// run() must not clobber IP (see below)
    return Ret{ 0, sp, PASS };
#else  // !E4_TRAMP
    SPILL();  IP = ip;                /// resumable from IP
    return NULL;
#endif // E4_TRAMP
}

#if USE_PTHREAD
#define WAIT_FOR(cond) while(!(cond)) delay(1)
#define JMP_YIELD() JMP()

#else // !USE_PTHREAD
#define WAIT_FOR(cond) while(!(cond)) {                    \
    if (vm.id) {                                           \
        ip--; return doPAUSE(XT_PASS);                     \
    }  /* task: retry this word next turn */               \
    SPILL();                                               \
    bool ran = task_pause();                               \
    RELOAD();                                              \
    if (!ran) yield();                                     \
}
#define JMP_YIELD()                                        \
    JMP();                                                 \
    if (vm.id && !((++vm.spin) & 0x3fff)) return doPAUSE(XT_PASS)

#endif // USE_PTHREAD

#else  // !DO_MULTITASK
#define WAIT_FOR(cond)
#define JMP_YIELD() JMP()

#endif // DO_MULTITASK

#define UNNEST()     {                                     \
        if (RDEPTH <= 0) return doSTOP(XT_PASS);           \
        ip = XT(RPOP());                                   \
        NEXT();                                            \
    }

#if (E4_TRAMP && XT0_U32)
extern "C" void e4_run(XT_ARGS, Ret *out);
static void run(XT_ARGS) {
    Ret o;
    e4_run(XT_PASS, &o);
#if E4_RTOP
    RP = o.rp - RS;
#endif // E4_RTOP
    SP = o.sp - SS;
    o.sp[-1] = o.tos;
}
#elif E4_TRAMP
static void run(XT_ARGS) {            ///< reference C trampoline
    while (ip) {
        FPTR fp = NEXT_FP;            /// * consumes *ip++
        Ret  r  = fp(XT_PASS);
        ip = r.ip;  sp = r.sp;  tos = r.tos;
#if E4_RTOP
        rp = r.rp;
#endif // E4_RTOP
    }
#if E4_RTOP
    RP = rp - RS;
#endif // E4_RTOP
    SP = sp - SS;
    sp[-1] = tos;
}
#endif // (E4_TRAMP && XT0_U32)

///> common launcher: load VM state into registers, run fp, let doSTOP/doPAUSE spill back
static _INLINE_ void launch(VM &vm, FPTR fp, IU *ip) {
    vm.state = RUN;                 /// * a slice is executing
#if E4_XT0
    UFP xt0  = Code::XT0;           ///< loaded ONCE from RAM at slice entry
#endif // E4_XT0
    DU *sp  = SS + SP;
    DU  tos = TOS;                  /// Direct load. Unguarded garbage behavior if empty
#if E4_NOS
    DU  nos  = NOS;
#endif // E4_NOS
    
#if E4_RTOP
    DU *rp   = RS + RP;
#endif // E4_RTOP
    
#if E4_TRAMP
    Ret r = fp(XT_PASS);            /// * trampoline record
    run(XT_PASR);
#else  // !E4_TRAMP
    fp(XT_PASS);                    /// * the whole word chain runs by tail calls;
                                    /// * doSTOP returns
#endif // E4_TRAMP
}

void nest(VM& vm) {
    if (!IP) {                      /// * nothing to resume
        VM_IDLE(vm);
        return;
    }
    IU  *ip = IP;
    FPTR fp = (FPTR)(Code::XT0 | (UFP)*ip++);     /// * adjust ip
    DEBUG("nest(%08x) sp%d, rp%d\n", *ip, DEPTH, (int)RDEPTH);
    
    launch(vm, fp, ip);
}

void CALL(VM &vm, const Code &c) {
    if (c.is_udf()) {
        RS[RP++] = TOK(gStop);
        IP = (IU*)c.xt;
        nest(vm);
    }
    else launch(vm, c.xt, gStop);   /// * primitive: run it, then NEXT lands on doSTOP
}
///
/// Message passing API example
///
void api_call(void *ptr) {
    printf("api: %s\n", (char*)ptr);
}

///====================================================================
///
///> eForth dictionary assembler
///  Note: sequenced by enum forth_opcode as following
///
///@name Built-in Dictionary (lambda-based, ROMable)
///@{
constexpr Code g_rom[] = {
    CODE("nop ",    {}),                             /// dict[0], not used, simplify find()
    CODE("_:",                                       ///< doLIST
         IU *w = XT(*ip++);                          /// * compiled as [doLIST][body ptr]
         RPUSH((DU)TOK(ip));                         /// * return address
         ip = w),
    CODE("_;",      ip = XT(RPOP())),                ///< EXIT
    CODE("_lit",                                     ///< doCONST
         DU v = *(DU*)ip;
         ip += sizeof(DU)/sizeof(IU);                /// * should DU/IU size different
         PUSH(v)),  /// doconst
    CODE("_val",    PUSH(CELL(OFF(ip))); UNNEST()),  /// doVALUE
    CODE("_var",    PUSH(OFF(ip)); UNNEST()),        /// doVARIABLE
    CODE("_str",
         U16 len = *(U16*)ip;                        /// 2-byte length
         char *str = (char*)ip + sizeof(U16);
         PUSH((DU)OFF(str));
         PUSH((DU)len);
         int bsz = sizeof(U16) + len + 1;            /// 16-bit len + string + '\0'
         ip = (IU*)((U8*)ip + ALIGN(bsz))),
    CODE("_dotq",
         U16 len = *(U16*)ip;
         char *str = (char*)ip + sizeof(U16);
         pstr(str);
         int bsz = sizeof(U16) + len + 1;
         ip = (IU*)((U8*)ip + ALIGN(bsz))),
    CODE("_create", PUSH(OFF(++ip)); ip++),
    CODE("_does>",
         IU *t = (IU*)dict[-1]->xt;                  ///< memory pointer to pfa 
         *(t+1) = TOK(ip);                           /// * encode does> body token, and bail
         UNNEST()),
    CODE("_next",
         if (GT(RTOP -= DU1, -DU1)) { JMP_YIELD(); } ///> loop done? no, loop back
         else { RDROP(1); ip++; }),                  /// * yes, bail!
    CODE("_loop",
         if (GT(RPIC(2), RTOP += DU1)) { JMP_YIELD(); } ///> loop done? no, loop back
         else { RDROP(3); ip++; }),                  /// * pop off (leave_tgt, limit, index)
    CODE("_bran", JMP()),                            ///< unconditional jmp
    CODE("_0bran",if (ZEQ(POP())) JMP(); else ip++), /// conditional jmp
    CODE("_vbran",
         IU tgt = *ip;                               /// * does> target token (0 if none)
         PUSH(OFF(ip + 1));                          /// * put param addr on tos
         if (tgt) ip = XT(tgt); else UNNEST()),      /// * jump to does> body, or return
    CODE("_for", RPUSH(POP())),                      ///< push counter
    CODE("_do",                                      /// ( limit start -- ), RS: ( -- leave_tgt limit start )
         IU tgt = *ip++;
         DU t = POP(); DU n = POP();
         RPUSH((DU)tgt); RPUSH(n); RPUSH(t)),        /// R[exit_ip, start, limit]
    CODE("_to", IU i = POPI(); CELL(i) = POP()),     /// runtime of compiled "to" ( n addr -- )
    CODE("_is", IU t = POPI(); ICELL(POPI()) = t),   /// runtime of compiled "is" ( addr tok -- )
    ///
    /// @defgroup Stack ops
    /// @brief - opcode sequence can be changed below this line
    /// @{
    CODE("dup",     PUSH(tos)),
    CODE("drop",    POP()),
    CODE("over",    DU v = nos; PUSH(v)),
    CODE("swap",    std::swap(tos, nos)),
    CODE("rot",     DU n = PIC(3); DU m = nos; PIC(3) = m; nos = tos; tos = n),
    CODE("-rot",    DU n = tos; tos = nos; nos = PIC(3); PIC(3) = n),
    CODE("pick",    int i = (int)UINT(tos); tos = i ? sp[-2 - i] : nos),
    CODE("nip",     nos = PIC(3); sp--),
    CODE("?dup",    if (!ZEQ(tos)) { DU v = tos; PUSH(v); }),
    /// @}
    /// @defgroup Stack ops - double
    /// @{
    CODE("2dup",    DU v1 = nos; DU v2 = tos; PUSH(v1); PUSH(v2)),
    CODE("2drop",   POP(); POP()),
    CODE("2over",   DU v1 = PIC(4); DU v2 = PIC(3); PUSH(v1); PUSH(v2)),
    CODE("2swap",
         DU v1 = tos; DU v2 = nos;
         tos = PIC(3); nos = PIC(4); PIC(3) = v1; PIC(4) = v2),
    /// @}
    /// @defgroup ALU ops
    /// @{
    CODE("+",       ALU(+)),
    CODE("*",       ALU(*)),
    CODE("-",       ALU(-)),
    CODE("/",       ALU(/)),
    CODE("mod",     ALU(%)),
    CODE("*/",                                       ///< ( a b c -- a*b/c )
         DU2 n = (DU2)nos * PIC(3);
         tos = (DU)(n / tos);
         sp -= 2; nos = NOS),
    CODE("/mod",
         DU n = nos; DU t = tos; DU m = MOD(n, t);
         nos = m; tos = INT(n / t)),
    CODE("*/mod",                                    ///< ( a b c -- (a*b)%c )
         DU2 n = (DU2)PIC(3); n *= nos;
         DU2 t = tos;
         DU  m = MOD(n, t); DU q = INT(n / t);
         sp--; nos = m; tos = q),                    /// sp-- first: nos may live in memory
    CODE("and",     UALU(&)),
    CODE("or",      UALU(|)),
    CODE("xor",     UALU(^)),
    CODE("rshift",  UALU(>>)),
    CODE("lshift",  UALU(<<)),
    CODE("max",     tos = std::max(nos, tos); FILL()),
    CODE("min",     tos = std::min(nos, tos); FILL()),
    CODE("abs",     tos = ABS(tos)),
    CODE("negate",  tos = -tos),
    CODE("invert",  tos = ~UINT(tos)),
    CODE("2*",      tos *= 2),
    CODE("2/",      tos /= 2),
    CODE("1+",      tos += 1),
    CODE("1-",      tos -= 1),
#if USE_FLOAT
    CODE("fmod",    ALU(%)),
    CODE("f>s",     tos = INT(tos)),
#else
    CODE("f>s",     /* do nothing */),
#endif // USE_FLOAT
    /// @}
    /// @defgroup Logic ops
    /// @{
    CODE("0=",      tos = BOOL(ZEQ(tos))),
    CODE("0<",      tos = BOOL(LT(tos, DU0))),
    CODE("0>",      tos = BOOL(GT(tos, DU0))),
    CODE("=",       CMP(EQ)),
    CODE(">",       CMP(GT)),
    CODE("<",       CMP(LT)),
    CODE("<>",      CMP(!EQ)),
    CODE(">=",      CMP(!LT)),
    CODE("<=",      CMP(!GT)),
    CODE("u<",      UCMP(LT)),
    CODE("u>",      UCMP(GT)),
    /// @}
    /// @defgroup IO ops
    /// @{
    CODE("base",    PUSH(vm.base)),                  /// address of radix byte
    CODE("decimal", *BASE=10),
    CODE("hex",     *BASE=16),
    CODE("bl",      PUSH(0x20)),
    CODE("cr",      dot(CR)),
    CODE(".",       dot(DOT,  POP(), *BASE)),
    CODE("u.",      dot(UDOT, POP(), *BASE)),
    CODE(".r",      IU w = POPI(); dotr(w, POP(), *BASE)),
    CODE("u.r",     IU w = POPI(); dotr(w, POP(), *BASE, true)),
    CODE("type",    POP(); pstr((const char*)MEM(POP()))),
    CODE("key",                                      /// ( -- c ), -1 at end of input
         WAIT_FOR(io_rx_ready() || io_rx_eof());
         PUSH(io_rx_get())),
    CODE("key?", PUSH(io_rx_ready() ? -1 : 0)),      /// ( -- f )
    IMMD("char",                                     /// ( -- c ), fetch input char
         const char *w = WORD(); DU c = w[0];
         if (vm.compile) {
             add_xt("_lit"); add_du(c);
         }
         else PUSH(c)),
    CODE("emit",    dot(EMIT, POP())),
    CODE("space",   dot(SPCS, DU1)),
    CODE("spaces",  dot(SPCS, POP())),
    /// @}
    /// @defgroup Literal ops
    /// @{
    IMMD("(",       SCAN(')')),
    IMMD(".(",      pstr(SCAN(')'))),
    IMMD("\\",      SCAN('\n')),
    IMMD("s\"",     s_quote(XT_PASS, false)),
    IMMD(".\"",     s_quote(XT_PASS, true)),
    /// @}
    /// @defgroup Branching ops
    /// @brief - if...then, if...else...then
    /// @{
    IMMD("if",
         add_xt("_0bran");                           /// if    ( -- here )
         PUSH(HERE);                                 /// save ip0
         add_iu(0)),
    IMMD("else",                                     /// else ( here -- there )
         add_xt("_bran");
         IU tgt  = HERE;                             /// save target
         add_iu(0);
         ICELL(POPI()) = HERE_TGT;                   /// patch ip0
         PUSH(tgt)),
    IMMD("then",
         ICELL(POP()) = HERE_TGT),                   /// backfill jump address
    /// @}
    /// @defgroup Loops
    /// @brief  - begin...again, begin...f until, begin...f while...repeat
    /// @{
    IMMD("begin", PUSH(HERE)),
    IMMD("again", add_xt("_bran");  SETJMP()),       /// again    ( there -- )
    IMMD("until", add_xt("_0bran"); SETJMP()),       /// until    ( there -- )
    IMMD("while",                                    /// while    ( there -- there here )
         add_xt("_0bran");
         PUSH(HERE);
         add_iu(0)),
    IMMD("repeat",                                   /// repeat    ( there1 there2 -- )
         add_xt("_bran");
         IU *t = &ICELL(POPI());                     /// set forward and loop back address
         SETJMP();
         *t = HERE_TGT),
    /// @}
    /// @defgroup FOR...NEXT loops
    /// @brief  - for...next, for...aft...then...next
    /// @{
    IMMD("for" ,    add_xt("_for"); PUSH(HERE)),     /// for ( -- here )
    IMMD("next",    add_xt("_next"); SETJMP()),      /// next ( here -- )
    IMMD("aft",                                      /// aft ( here -- here there )
         POP();
         add_xt("_bran");
         IU h = HERE;
         add_iu(0);
         PUSH(HERE);
         PUSH(h)),
    /// @}
    /// @}
    /// @defgroup DO..LOOP loops
    /// @{
    IMMD("do" ,                                      /// do ( -- leave_here loop_here )
         add_xt("_do");
         PUSH(HERE);                                 /// save leave target patch slot
         add_iu(0);
         PUSH(HERE)),                                /// save loop body start
    CODE("i",       PUSH(RTOP)),
    CODE("j",       PUSH(RPIC(4))),
    CODE("leave",   RDROP(2); ip = XT(RPOP())),      /// NOTE: exits the word, not just the loop
    CODE("unloop",  RDROP(3)),                       /// drop DO...LOOP 3-cell frame
    IMMD("loop",                                     /// loop ( leave_here loop_here -- )
         add_xt("_loop");
         SETJMP();                                   /// compile loop body start
         ICELL(POPI()) = HERE_TGT),                  /// backfill leave_tgt past _loop
    /// @}
    /// @defgroup return stack op
    /// @{
    CODE(">r",      RPUSH(POP())),
    CODE("r>",      PUSH(RPOP())),
    CODE("r@",      PUSH(RTOP)),                     /// same as I (the loop counter)
    /// @}
    /// @defgroup Compiler ops
    /// @{
    CODE("[",       vm.compile = false),
    CODE("]",       vm.compile = true),
    CODE(":",       vm.compile = def_word(WORD())),
    IMMD(";",       add_xt("_;"); vm.compile = false),
    ///=============================================================================
    CODE("variable",                                 /// create a variable
         def_word(WORD());
         add_xt("_var");
         add_du(0)),
    CODE("constant",                                 /// create a constant
         def_word(WORD());                           /// create a new word on dictionary
         add_xt("_lit");                             /// dovar (+parameter field)
         add_du(POP());
         add_xt("_;")),
    CODE("value",
         def_word(WORD());
         add_xt("_val");
         add_du(POP())),
    IMMD("postpone",  const Code *w = find(WORD()); if (w) add_w(w)),
    CODE("immediate", dict[-1]->imm()),              /// set immediate flag
    CODE("exit",    UNNEST()),                       /// early exit the colon word
    /// @}
    /// @defgroup metacompiler
    /// @brief - dict is directly used, instead of shield by macros
    /// @{
    CODE("exec",
         IU tok = TOK(MEM(POPI()));                  ///< colon word MEM[addr]
         const Code *w = tok2code(tok);              ///< fetch user Code
         CALL(vm, *w)),                              /// * execute word
    CODE("create",
         def_word(WORD());
         add_xt("_vbran");                            /// bran + offset field
         add_iu(0)),
    IMMD("does>",  add_xt("_does>")),
    IMMD("to",                                       /// alter the value of a VALUE: 3 to x
         const char *nm = WORD();
         const Code *w  = find(nm);
         if (!w) {
             pstr(nm); pstr("? ", CR);
             vm.compile = false;
         }
         else if (!w->is_udf() ||
                  *(IU*)w->xt != TOK(find("_val")->xt)) {
             pstr(w->name); pstr(" is not a VALUE", CR);
             vm.compile = false;
         }
         else {
             IU addr = DALIGN(OFF(w->pfa) + sizeof(IU));
             if (vm.compile) {
                 add_xt("_lit");
                 add_du(addr);
                 add_xt("_to");
             }
             else CELL(addr) = POP();
         }),
    IMMD("is",              /// ' y is x             /// alias a word, i.e. ' y is x
         const Code *w = find(WORD());
         if (w) {
             if (vm.compile) {
                 add_xt("_lit");
                 add_iu(TOK(w->xt));                     /// save token on stack
                 add_xt("_is");                          /// runtime: ( addr tok -- )
             }
             else ICELL(POPI()) = TOK(w->xt);
         }),
    ///
    /// be careful with memory access, especially BYTE because
    /// it could make access misaligned which slows the access speed by 2x
    ///
    CODE("@",     tos = CELL(tos)),                          /// w -- n  (offset from pmem[0])
    CODE("!",     IU w = POPI(); CELL(w) = POP()),           /// n w --
    CODE("c@",    tos = *MEM(tos)),                          /// w -- c  (zero-extended)
    CODE("c!",    IU w = POPI(); *MEM(w) = (U8)POP()),       /// c w --
    CODE("+!",    IU w = POPI(); CELL(w) += POP()),          /// n w --
    CODE("?",     IU w = POPI(); dot(DOT, CELL(w))),         /// w --
    CODE(",",     DU n = POP(); add_du(n)),                  /// n -- , compile a cell
    CODE("cells", tos = tos * sizeof(DU)),                   /// n -- n'
    CODE("allot", int n = POPI(); HERE += n),                /// n --
    CODE("th",    tos = nos + tos * sizeof(DU); FILL()),     /// w i -- w'
    /// @}
#if DO_MULTITASK
    /// @defgroup Multitasking ops
    /// @{
    CODE("task",                                             /// ( addr -- tid ), addr from '
         IU tok = TOK(MEM(POPI()));                          ///< colon word MEM[addr]
         const Code *w = tok2code(tok);                      ///< fetch user Code
         IU tid = 0;
         if (w && w->is_udf()) tid = task_create(tok);       ///< task slot
         else pstr("  ?colon word only\n");
         PUSH(tid)),                                         /// 0 = pool full
    CODE("start", IU t = POPI(); task_start(t)),             /// ( task_id -- )
    CODE("state@",IU t = POPI(); PUSH((DU)task_state(t))),   /// ( task_id -- n )
    CODE(".task", task_status()),                            /// ( -- ), print states
#if USE_PTHREAD
    CODE("pause", yield()),                                  /// take a breather
    CODE("join",  IU t = POPI(); SYNC(vm.join(t))),          /// ( task_id -- )
    CODE("stop", sp = SS; RRESET(); ip = gStop),             /// clear ss, rs, and stop
    CODE("send",  IU t = POPI(); IU n = POPI(); SYNC(vm.send(t, n))),  /// ( v1 v2 .. vn n tid -- ) pass values onto task's stack
    CODE("recv",  SYNC(vm.recv())),                          /// ( -- v1 v2 .. vn ) waiting for values passed by sender
    CODE("bcast", IU n = POPI(); SYNC(vm.bcast(n))),         /// ( v1 v2 .. vn -- )
    CODE("pull",                                             /// ( tid n -- v1 v2 .. vn )
         IU t = POPI(); IU n = POPI(); SYNC(vm.pull(t, n))),        
    CODE("lock",  vm.io_lock()),                             /// ( -- )
    CODE("unlock",vm.io_unlock()),                           /// ( -- )
    CODE("ms",    task_pause(POPI())),                       /// ( n -- )
#else // USE_PTHREAD
    CODE("pause",                                            /// ( -- )
         if (vm.id) return doPAUSE(XT_PASS);
         SYNC(task_pause())),
    CODE("abort", sp = SS; RRESET(); ip = gStop),            /// clear ss, rs, and stop
    CODE("ms",                                               /// ( n -- )
         int n = (int)POPI();
         if (vm.id) {                                        /// task: sleep without blocking the ring
             vm.wake = (U32)millis() + (U32)n;
             return doPAUSE(XT_PASS);                        /// ip is already past 'ms', resumes after it
         }
         SYNC(task_pause(n))),                               /// shell: drive the ring for n ms
#endif // USE_PTHREAD
#else  // !DO_MULTITASK
    CODE("ms",    delay(POPI())),                            /// ( n -- )
#endif // DO_MULTITASK
    /// @defgroup Debug ops
    /// @{
    CODE("rank",  PUSH(vm.id)),                              /// ( -- n ) vm/thread id
    CODE("here",  PUSH(HERE)),                               /// offset of pmem top
    IMMD("'",     const Code *w = find(WORD());
         if (w) PUSH(w->is_udf() ? (DU)OFF(w->pfa) : (DU)TOK(w->xt))),   /// udf: body offset, prim: code token
    CODE(".s",    SPILL(); ss_dump(vm)),
    CODE("words", words()),
    CODE("see",
         const Code *w = find(WORD());
         if (w) {
             pstr(": "); pstr(w->name, CR);
             if (w->is_udf()) see(TOK(w->xt), *BASE);
             else             pstr(" ( built-ins ) ;");
             dot(CR);
         }),
    CODE("depth", PUSH(DEPTH)),
    CODE("r",     PUSH(RDEPTH)),
    CODE("dump",
         U32 n = POPI();
         mem_dump(POPI(), n, *BASE)),
    CODE("dict",  dict_dump()),
    CODE("forget",
         const Code *w = find(WORD());                       /// bail, if not found
         if (w && w->is_udf()) {                             /// clear to specified word
             pmem.clear((int)((U8*)w->pfa - MEM0) - STRLEN(w->name));
             for (int i=dict.idx - 1; i >=0; dict.clear(i--)) {
                 if (dict[i] == w) { dict.clear(i); break; }
             }
         }
         else if (w) LOG("%s is built-in\n", w->name);       /// clear to 'boot'
    ),
    /// @}
    /// @defgroup OS ops
    /// @{
    CODE("mstat", mem_stat()),
    CODE("api",
         POP();                                             /// * pop off string len
         const char *addr = (const char*)MEM(POP());        /// * address to mem buffer
         SYNC(native_api(vm, addr, api_call))),
    IMMD("include",                                         /// include an OS file
         const char *f = WORD(); SYNC(load(vm, f))),  
    CODE("included",                                        /// include file spec on stack
         POP();                                             /// string length, not used
         const char *f = (const char*)MEM(POP());
         SYNC(load(vm, f))),                                /// include external file
    CODE("ok",    mem_stat()),
    CODE("clock", PUSH(millis())),
    CODE("rnd",   PUSH(RND())),                             /// generate random number
    CODE("bye",   if (vm.kind == K_SHELL) vm.state = STOP; ip = gStop),   /// shell: STOP survives doSTOP (it only leaves RUN)
    /// @}
    CODE("boot",  if (!vm.id) { dict.clear(); pmem.clear(); }),
};
constexpr int  g_romsz = sizeof(g_rom)/sizeof(Code);
///@}
///
///> init base of xt pointer and xtoff range check
///
#if !XT0_U32
UFP Code::XT0 = 0;                             ///< init for 32-bit
#endif // !XT0_U32
void dict_compile() {                          ///< compile built-in words into dictionary
#if __SIZEOF_POINTER__ == 8
    // 1. Grab the full 64-bit runtime address of your first primitive lambda
    U64 base = (U64)(g_rom[0].xt);
    
    // 2. Isolate the top 32 bits (the memory page segment)
    // Mask out the lower 32 bits so it's ready for a lightning-fast bitwise OR
#if XT0_U32
    (void)base;                                /// XT0 is constexpr 0, just verify below
#else
    Code::XT0 = base & XT0_MSK;
#endif
    
    // 3. Safety Verification
    // Ensure ALL primitives reside within this exact same 4GB segment boundary page
    ///  pmem and the stop cell must share the segment too, or tokens can't be expanded back
    if ((((UFP)&pmem[0] + E4_PMEM_SZ) & XT0_MSK) != Code::XT0 ||
        (((UFP)gStop)                 & XT0_MSK) != Code::XT0 ||
        (((UFP)doSTOP)                & XT0_MSK) != Code::XT0) {
        LOG("pmem/gStop %p %p %p not in the same 4GB segment as code %lx (use -no-pie, or allocate pmem low)!", &pmem[0], gStop, doSTOP, Code::XT0);
        exit(1);
    }
#endif // __SIZEOF_POINTER__ == 8 
}

void dict_validate() {
    UFP max = 0;

    for (int i = 0; i < g_romsz; i++) {
        UFP addr = (UFP)g_rom[i].xt;
        if (addr > max) max = addr;
    }
    if ((UFP)doSTOP > max) max = (UFP)doSTOP;
    U64 off = max - Code::XT0;

    LOG("XT0: 0x%zx, OFF: 0x%" PRIX64 "\n", Code::XT0, off);
    if (off > 0xFFFFFFFFULL)
        ERR("Execution memory space exceeds 32-bit offset limits!");
}
///====================================================================
///
///> ForthVM - Outer interpreter
///
DU2 parse_number(const char *idiom, int base, int *err) {
    int neg = 0;
    if (*idiom == '-') { neg = 1; idiom++; }
    switch (*idiom) {                        ///> base override
    case '%': base = 2;  idiom++; break;
    case '&':
    case '#': base = 10; idiom++; break;
    case '$': base = 16; idiom++; break;
    }
    char *p;
    *err = errno = 0;
#if USE_FLOAT
    DU2 n = (base==10)
        ? static_cast<DU2>(strtod(idiom, &p))
        : static_cast<DU2>(strtoll(idiom, &p, base));
#else  // !USE_FLOAT
    DU2 n = static_cast<DU2>(strtoll(idiom, &p, base));
#endif // USE_FLOAT
    if (errno || *p != '\0') *err = 1;
    return neg ? -n : n;
}

void forth_core(VM& vm, const char *idiom) {     ///> aka QUERY
    DEBUG("forth_core(%s) ", idiom);
    
    const Code *w = find(idiom);                 ///> * get token by searching through dict

    if (w) {                                     ///> * word found?
        if (vm.compile && !w->is_imm()) {        /// * in compile mode?
            add_w(w);                            /// * add to colon word
        }
        else CALL(vm, *w);                       /// * execute word
        
        if ((int)vm.ss.idx < 0) {                /// * underflow guard
            vm.ss.idx  = 0;
            vm.compile = false;
            vm.state   = QUERY;
            fin_drop();
            pstr("stack underflow", CR);
        }
        return;
    }
    /// try as a number
    int err = 0;
    DU  n   = parse_number(idiom, *BASE, &err);
    if (err) {                           /// * not number
        pstr(idiom); pstr("? ", CR);     ///> display error prompt
        if (errno) pstr(strerror(errno), CR); ///> and error description
        vm.compile = false;              ///> reset to interpreter mode
        vm.state   = QUERY;              ///> skip the entire input buffer
        fin_drop();                      /// * skip the rest of the line
        return;
    }
    DEBUG(" => %d\n", n);
    /// is a number
    if (vm.compile) {                    /// * a number in compile mode?
        add_xt("_lit");                  ///> add to current word
        add_du(n);
    }
    else {
        vm.ss.push(n);                   ///> or, add value onto data stack
    }
}
///====================================================================
///
/// Forth VM external command processor
///
void forth_init() {
    static bool init    = false;
    if (init) return;                    ///> check dictionary initilized

    pmem = _pmem_buf;
    if (!dict.v || !pmem.v) {
        LOG("forth_init memory allocation failed, %s...\n", "bail");
        exit(0);
    }
    MEM0 = &pmem[0];
    if ((UFP)MEM0 & 3) { ERR("pmem not 4-byte aligned"); exit(1); }

    uvar_init();                         /// * initialize user area
    vm_pool_init();                      /// * initialize thread pool
    VM &vm0   = vm_get(0);               /// * initialize main vm
    vm0.state = QUERY;
    vm0.ip    = (IU*)MEM0;

    for (int i = pmem.idx; i < USER_AREA; i+=sizeof(IU)) {
        add_iu(0xffff);                  /// * reserved user area
    }
    pmem.readonly_below(USER_AREA);      /// * USER_AREA protected
    dict_compile();                      ///> compile dictionary
    dict_validate();                     ///< collect XT0, and check xtoff range

    init = true;
}

void forth_teardown() {
    vm_pool_stop();
}

int forth_vm(const char *line, void(*hook)(int, const char*)) {
    FORTH_LOCK();                        /// * sessions share the engine
    VM &vm = vm_get(0);                  ///< get main thread
    fout_setup(hook);

    if (vm.state == QUERY || vm.state == STOP) {       /// * idle shell: fresh line
        fin_setup(line);                 /// * tib = line, obuf cleared
        vm.state = QUERY;
    }
    char idiom[E4_IBUF_SZ];
    if (vm.state == NEST) {
        nest(vm);                        /// * resume the word that paused
    }
    else {
        while (fetch(idiom, E4_IBUF_SZ)) {
            forth_core(vm, idiom);
            if (vm.state == STOP) break; /// * bye
        }
    }
    if (!vm.compile) {
        ss_dump(vm);
        pstr("ok", CR);
    }
    FORTH_UNLOCK(vm.compile);
    
    return vm.state == STOP;             /// * shell ended (bye)
}


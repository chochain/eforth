///
/// @file
/// @brief eForth - System dependent functions (C-Style Optimization)
///
#include <cstdio>                             /// snprintf, sprintf, printf
#include <cstring>                            /// strlen, strcmp, strchr
#include <cstdarg>                            /// va_list, va_start, va_end
#include "ceforth.h"

#if !(ARDUINO || ESP32) && !defined(_WIN32) && !defined(_WIN64)
#include <poll.h>                             /// poll
#include <unistd.h>                           /// read
#endif // !(ARDUINO || ESP32) && !defined(_WIN32) && !defined(_WIN64)
///
///> Console input/output primitives (platform dependent)
///
///  io_rx_ready()  a byte can be read now (never blocks)
///  io_rx_get()    next byte, or -1 if none (never blocks on POSIX/Arduino)
///  io_rx_eof()    input has ended (Ctrl-D, closed pipe); always false on a device
///  io_tx_free()   bytes that can be written without waiting
///
#if (ARDUINO || ESP32)
bool io_rx_ready()  { return Serial.available() > 0; }
int  io_rx_get()    { return Serial.read(); }
bool io_rx_eof()    { return false; }
int  io_tx_free()   { return Serial.availableForWrite(); }

#elif defined(_WIN32) || defined(_WIN64)      // no poll(): main.cpp falls back to blocking getline
bool io_rx_ready()  { /* select() on fd 0, zero timeout */ return false; }
int  io_rx_get()    { return getchar(); }
bool io_rx_eof()    { return false; }
int  io_tx_free()   { return 1 << 20; }

#else // POSIX desktop: (poll fd 0 directly, no stdio buffering)
#if USE_PTHREAD
static  MUTEX       _rx_mtx;
#define IO_GUARD    lock_guard<mutex> _grd_(_rx_mtx)
#else // !USE_PTHREAD
#define IO_GUARD
#endif // USE_PTHREAD

static int   _rx  = -1;                       ///< one-byte lookahead
static bool  _eof = false;                    ///< end of input seen
static bool _io_rx_ready() {                  ///< locked internal
    if (_rx >= 0) return true;
    if (_eof)     return false;
    struct pollfd p = { 0, POLLIN, 0 };
    if (poll(&p, 1, 0) <= 0) return false;    /// * nothing waiting
    unsigned char c;
    ssize_t r = read(0, &c, 1);
    if (r == 0) _eof = true;                  /// * Ctrl-D or end of pipe
    if (r != 1) return false;
    _rx = c;
    return true;
}
bool io_rx_ready()  { IO_GUARD; return _io_rx_ready(); }
int  io_rx_get()    { IO_GUARD; if (!_io_rx_ready()) return -1; int c = _rx; _rx = -1; return c; }
bool io_rx_eof()    { IO_GUARD; return _eof; }
int  io_tx_free()   { return 1 << 20; }       /// * stdout never blocks us
#endif // (ARDUINO || ESP32)

// ==================== STREAM REPLACEMENTS ====================
static const char *tib = nullptr;             ///< Replaces istringstream (Tracks remaining input)
static char *tob = nullptr;                   ///< Cursor for continuous appending
static char obuf[E4_OBUF_SZ];                 ///< Replaces ostringstream (Scratch formatting buffer)

void (*fout_cb)(int, const char*) = nullptr;  ///< forth output callback function

/// Clear and flush the custom output buffer layout straight down to the callback
static void fout_flush(char post='\0') {
    if (tob == obuf) return;
    
    if (post) *tob++ = post;
    *tob = '\0';                              /// Null-terminate
    int n = strlen(obuf);                     ///< output buf length
    while (io_tx_free() < n) yield();         /// wait for UART drains
    if (fout_cb) fout_cb(n, obuf);            /// callback
    tob = obuf;                               /// Reset pointer position
}

/// Appends formatted data onto our string block safely
static void fout(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int sz0 = E4_OBUF_SZ - (tob - obuf) - 1;
    if (sz0 > 0) {
        int sz = vsnprintf(tob, sz0, fmt, args);
        if (sz > 0) tob += (sz < sz0) ? sz : sz0;
    }
    va_end(args);
}

static const char* _format(DU v, int b, char* buf, int max, int w, char fill=' ') {
    int  dec = (b == 10);
    bool is_neg = (dec && v < 0);
    U32  n   = is_neg ? UINT(-v) : UINT(v);

    int i    = max - 1;
    buf[i]   = '\0';                        /// zero terminate
    
    do {                                    /// fill digits
        U8 d = (U8)(n % b);
        n /= b;
        buf[--i] = (d > 9) ? ((d - 10) + 'a') : (d + '0');
    } while (n && i > 0);
    
    if (fill == '0') {
        int fw = max - w;                   /// fill width
        if (is_neg  && fw < 1) fw = 1;
        if (!is_neg && fw < 0) fw = 0;

        while (i > fw) buf[--i] = '0';      /// pad leading zeros
        if (is_neg) buf[--i] = '-';         /// prefix negative sign
    } 
    else if (is_neg) {
        if (i > 0) buf[--i] = '-';
    }
    return &buf[i];
}
/// =============================================================
#define SSV        (vm.ss)                 /**< parameter stack (per task)              */
#define RSV        (vm.rs)                 /**< return stack (per task)                 */
#define MEM(a)    (MEM0 + (IU)UINT(a))     /**< pointer to address fetched from pmem    */
#define TONAME(w) (dict[w]->pfa - STRLEN(dict[w]->name))

///====================================================================
///
///> IO functions
///
void fin_setup(const char *line) {
    obuf[0] = '\0';                       /// * clean output buffer safely
    tob = obuf;
    tib = line;                           /// * reload pointer reference directly
}

void fout_setup(void (*hook)(int, const char*)) {
#if (ARDUINO || ESP32)
    auto cb = [](int n, const char *rst) { Serial.write((const uint8_t*)rst, n); };
#else  // !(ARDUINO || ESP32)
    auto cb = [](int, const char *rst) { printf("%s", rst); };
#endif // (ARDUINO || ESP32)
    fout_cb = hook ? hook : cb;           ///< serial output hook up
}
///
///> per-VM input swap: tib/obuf stay global, the engine lock makes that safe
///
#if DO_MULTITASK && !USE_PTHREAD
void io_attach(VM &vm) {
    if (!tob) { obuf[0] = '\0'; tob = obuf; }
    tib = vm.tib;
}
void io_detach(VM &vm) {
    vm.tib = tib;
    fout_flush();
    tib = nullptr;
}
void fin_drop() { tib = nullptr; }
#else  // DO_MULTITASK && !USE_PTHREAD
void io_attach(VM &) {}
void io_detach(VM &) {}
void fin_drop() { tib = nullptr; }
#endif // DO_MULTITASK && !USE_PTHREAD
///
///> one scheduling round for the host loop, called when no input is waiting
///  Cooperative tasker only (DO_MULTITASK && !USE_PTHREAD); otherwise a no-op.
///  @return false if any task ran
///
bool handle_idle() {
#if DO_MULTITASK && !USE_PTHREAD
    if (!tob) return false;              /// * before the first line no task can exist
    if (!forth_lock(0)) return true;     /// * a session slice owns the engine: not idle
    fout_setup(nullptr);                 /// * free-running tasks print to the serial console
    tib = nullptr;                       /// * the last line's buffer is gone; tasks must not parse it
    bool ran = task_pause();             /// * each NEST task runs to its next pause or end
    fout_flush();                        /// * their output goes out now, not on the next line
    forth_unlock();
    return ran;
#else  // (DO_MULTITASK && !USE_PTHREAD)
    return false;
#endif // (DO_MULTITASK && !USE_PTHREAD)
}

const char *scan(char c, char *buf, int max) {
    if (!tib || *tib == '\0') { buf[0] = '\0'; return buf; }

    const char *next = strchr(tib, c);
    if (next) {
        size_t len = next - tib;
        if (len >= (size_t)max) len = max - 1;
        strncpy(buf, tib, len);
        buf[len] = '\0';
        tib = next + 1; 
    }
    else {
        strncpy(buf, tib, max - 1);
        buf[max - 1] = '\0';
        tib += strlen(tib); 
    }
    return buf;
}

int fetch(char *buf, int max) {
    if (!tib) return 0;
    
    while (*tib == ' ' || *tib == '\t' || *tib == '\r' || *tib == '\n') {
        tib++;
    }
    if (*tib == '\0') return 0;

    int idx = 0;
    while (*tib != '\0' && *tib != ' ' && *tib != '\t' && 
           *tib != '\r' && *tib != '\n' && idx < max - 1) {
        buf[idx++] = *tib++;
    }
    buf[idx] = '\0';
    return (idx > 0);
}

const char *word(char *buf, int max) {    ///< get next idiom
    if (!fetch(buf, max)) buf[0] = '\0';
    return buf;
}

void spaces(int n) { for (int i = 0; i < n; i++) fout(" "); }
void dot(io_op op, DU v, int base) {
    switch (op) {
    case CR:    fout_flush('\n'); break; 
    case DOT: {
        char tmp[66];
        const char *vstr = _format(v, base, tmp, sizeof(tmp), 0);
        fout("%s ", vstr);
    } break;
    case UDOT: {
        char tmp[66];
        const char *vstr = _format(static_cast<U32>(v), base, tmp, sizeof(tmp), 0);
        fout("%s ", vstr);
    } break;
    case EMIT:  { char b = (char)UINT(v); fout("%c", b); } break;
    case SPCS:  spaces(UINT(v));                           break;
    default:    fout("unknown io_op=%d\n", op);            break;
    }
}

void dotr(int w, DU v, int base, bool u) {
    char tmp[66];
    // Pass width and current fill state down to the radix helper
    char *vstr = (char*)_format(v, base, tmp, sizeof(tmp), w);
    int  len   = (int)strlen(vstr);
    
    // If the string is shorter than 'w', it means we used space padding (' ')
    if (w > len) {
        int spcs = w - len;
        for (int i = 0; i < spcs; i++) fout(" ");
    }
    fout("%s", vstr);
}

void pstr(const char *str, io_op op) {
    fout("%s", str);
    if (op == CR) fout_flush('\n');
}

///====================================================================
///
///> Debug functions
///
/// Token <-> pointer helpers (cells in pmem hold 32-bit tokens of real addresses)
///   primitive : token of its function address (lambda in g_rom)
///   colon word: token of its body address in pmem, compiled as [_:][body token]
///   branches  : token of the target address in pmem
///
#define PTR(t)  ((const IU*)(Code::XT0 | (UFP)(IU)(t)))    /**< token => address                */
#define OFF(p)  ((IU)((const U8*)(p) - MEM0))              /**< address => offset in pmem       */
#define TOK(p)  (Code::Token((void*)(p)))

const Code *tok2code(IU tok) {                               ///< reverse lookup, same order as find()
    for (int i = dict.idx - 1; i >= 0; --i) {                /// * user words first, newest first
        if (TOK(dict[i]->xt) == tok) return dict[i];
    }
    for (int i = g_romsz - 1; i > 0; --i) {                 /// * then built-ins, skipping dict[0] "nop"
        if (TOK(g_rom[i].xt) == tok) return &g_rom[i];
    }
    return nullptr;
}
static const U8 *word_end(IU pfa) {                         ///< end of a colon word's parameter area
    for (int i = dict.idx - 1; i >= 0; --i) {
        if (TOK(dict[i]->xt) != pfa) continue;
        return (i + 1 < dict.idx)
            ? (const U8*)dict[i + 1]->name                  /// * next word's name field
            : (const U8*)&pmem[pmem.idx];                   /// * or end of pmem
    }
    return (const U8*)&pmem[pmem.idx];
}
static int nvar_cells(const U8 *end, const IU *data) {     ///< # of DU cells from data to end of word
    int bytes = (int)(end - (const U8*)data);
    return bytes > 0 ? bytes / (int)sizeof(DU) : 0;
}
///
/// How to decode the cells that follow an opcode (everything else is a plain, operand-less primitive)
///
typedef enum { NOP, ENTER, EXIT, LIT, VAR, VBRAN, STR, DOTQ, BRAN } see_op;
static const struct { const char *name; see_op op; } SEE_OP[] = {
    { "_:",    ENTER },                     ///< [_:][body token]
    { "_;",    EXIT  },                     ///< end of word
    { "_lit",  LIT   },                     ///< [_lit][value]
    { "_var",  VAR   },                     ///< [_var][data...]
    { "_val",  VAR   },                     ///< [_val][value]
    { "_vbran",VBRAN },                     ///< [vbran][does> token][data...]
    { "_str",  STR   },                     ///< [_str][len16, chars, 0, pad]
    { "_dotq", DOTQ  },                     ///< [_dotq][len16, chars, 0, pad]
    { "_bran", BRAN  }, { "_0bran", BRAN }, ///< [op][target token]
    { "_next", BRAN  }, { "_loop",  BRAN },
    { "_do",   BRAN  },
};
static see_op get_op(const Code *c) {
    for (const auto &o : SEE_OP) {
        if (!strcmp(c->name, o.name)) return o.op;
    }
    return NOP;
}

void see(IU pfa, int base) {                                ///< disassemble a colon word
    const IU *ip = PTR(pfa);                                ///< body address from token
    const U8 *wend = word_end(pfa);                         ///< end of this word's pmem
    bool done = false;
    char tmp[66];
    auto num = [&](DU v) { return _format(v, base, tmp, sizeof(tmp), 0); };

    for (int guard = 0; guard < 256 && !done; guard++) {    ///> guard against a runaway
        IU tok = *ip;
        const Code *c = tok2code(tok);
        fout("  ");
#if CC_DEBUG
        fout("( %04x ) ", OFF(ip));
#endif // CC_DEBUG
        if (!c) {                                           /// * not an opcode we know
            fout("?? %08x", tok);
            fout_flush('\n');
            done = true;
            break;
        }
        const IU *nx  = ip + 1;                             ///< next cell (after opcode)
        bool      end = false;

        switch (get_op(c)) {
        case ENTER: {
            const Code *w = tok2code(*nx++);
            fout("%s", w ? w->name : "?");
        } break;
        case EXIT:  fout(";"); end = true;                     break;
        case LIT: {
            fout("%s ( lit )", num(*(const DU*)nx));
            nx += sizeof(DU) / sizeof(IU);                  /// * same advance as _lit
        } break;
        case VAR:
        case VBRAN: {
            bool is_var = get_op(c) == VAR;
            fout("%s", c->name);
            if (!is_var && *nx) fout(" does> $%04x", OFF(PTR(*nx)));
            if (!is_var) nx++;                              /// * skip does> cell
            const DU *d = (const DU*)nx;
            int n = nvar_cells(wend, nx);
            for (int i = 0; i < n; i++) fout(" %s", num(d[i]));
            end = true;                                     /// * data ends the word
        } break;
        case STR:
        case DOTQ: {
            U16 len = *(const U16*)nx;
            fout(get_op(c) == STR
                 ? "s\" %s\"" : ".\" %s\"", (const char*)nx + sizeof(U16));
            nx = (const IU*)((const U8*)nx + ALIGN(sizeof(U16) + len + 1));
        } break;
        case BRAN: fout("%s $%04x", c->name, OFF(PTR(*nx++))); break;
        default:   fout("%s", c->name);                        break;
        }
        fout_flush('\n');
        if (end) { done = true; break; }
        ip = nx;
    }
    if (!done) { fout("  ..."); fout_flush('\n'); }       /// * listing was truncated
}

void words() {
    const int WIDTH = 56;
    auto blip = [](int &sz, int i, const Code &c) {
        const char *nm = c.name;
        const int  len = strlen(nm);
#if CC_DEBUG > 1
        if (nm[0]) {
#else  //  CC_DEBUG > 1
        if (nm[len-1] != ' ') {
#endif // CC_DEBUG > 1
            sz += len + 2;
            fout("  %s", nm);
        }
        if (sz > WIDTH) {
            sz = 0;
            fout_flush('\n');
        }
    };
    int sz = 0;
    for (int i = 0; i < g_romsz;  ++i) blip(sz, i, g_rom[i]);
    for (int i = 0; i < dict.idx; ++i) blip(sz, i, *dict[i]);
    fout_flush('\n');
}

static int load_dp = 0;
void load(VM &vm, const char* fn) {
    load_dp++;                           /// * increment depth counter
    RSV.push(*vm.ip);                    /// * save context
    RSV.push(vm.state);
    vm.state = QUERY;                    /// * nested outer loop parses fresh lines
    forth_include(fn);                   /// * include file
    vm.state = static_cast<vm_state>(RSV.pop());
    *vm.ip   = UINT(RSV.pop());          /// * context restored
    --load_dp;                           /// * decrement depth counter
}

void ss_dump(VM &vm) {
    if (load_dp) return;                 /// * skip when including file
    
    for (int i=0; i<SSV.idx; i++) {
        char tmp[66];
        fout("%s ", _format(SS[i], *MEM(vm.base), tmp, sizeof(tmp), 0));
    }
    fout_flush();
}
void mem_dump(U32 p0, IU sz, int base) {
    auto spc = [](int j) { return j % 4 == 3 ? " " : ""; };
    for (IU i=p0 & ~15; i<=(p0+sz); i+=16) {
        fout("%08zx %04x: ", (UFP)&pmem[i], i);
        for (int j=0; j<16; j++) {
            U8 c = pmem[i+j];
            fout("%02x%s", (int)c, spc(j));
        }
        fout(" ");
        for (int j=0; j<16; j++) {
            U8 c = pmem[i+j] & 0x7f;
            fout("%c", ((c==0x7f||c<0x20) ? '.' : c));
        }
        fout_flush('\n');
        yield();
    }
}

void dict_dump() {
    auto blip = [](int i, const Code &c) {
        fout("%03d> xt=%p, attr=%x, xtoff=%08zx %s\n",
             i, c.xt, (c.attr & 0x3), (UFP)c.xt & 0xFFFFFFFF, c.name);
        fout_flush();
    };
    fout("XT0=%zx\n", Code::XT0);
    for (int i=0; i < g_romsz; i++)  blip(i, g_rom[i]);
    for (int i=0; i < dict.idx; i++) blip(i, *dict[i]);
}
///====================================================================
///
///> Native Messaging/LVGL/Javascript Formatter API
///
void native_api(VM &vm, const char *fmt, void(*callback)(void *msg)) { ///> ( p1 p2...pn addr u -- )
    // 1. Scan format string to count specifiers and pop arguments in LIFO order
    DU args[16];                                ///< for any Logo/Java API call
    int argc = 0;
    for (const char *p = fmt; *p; p++) {
        if (*p == '%' && p[1]) {
            if (p[1] != '%' && argc < 16) argc++;
            p++;                                /// * skip specifier char
        }
    }
    for (int k = argc - 1; k >= 0; k--) {
        args[k] = SSV.pop();                    /// * top of stack -> last argument
    }

    // 2. Single forward pass to format into pad cleanly
    char buf[E4_OBUF_SZ];
    char *out = buf;
    char *end = buf + sizeof(buf) - 1;
    int idx = 0;

    for (const char *p = fmt; *p && out < end; p++) {
        if (*p != '%' || !p[1]) {               /// skip %%
            *out++ = *p;
            continue;
        }
        p++;                                    /// Advance to format character
        int n = 0;
        switch (*p) {
        case '%': *out++ = '%';                                                          break;
        case 'd': n = snprintf(out, end - out, "%d", (int)UINT(args[idx++]));            break;
        case 'f': n = snprintf(out, end - out, "%g", (double)args[idx++]);               break;
        case 'x': n = snprintf(out, end - out, "0x%x", (unsigned int)UINT(args[idx++])); break;
        case 's': {                             /// Forth string on stack: ( addr len )
            U32 addr = (U32)UINT(args[idx++]);  /// Pushed first -> args[idx]
            idx++;                              /// Skip len (pushed second -> args[idx+1])
            n = snprintf(out, end - out, "%s", (const char *)MEM(addr));
            break;
        }
        case 'p': {                             /// Forth buffer/array: ( addr len )
            U32 addr = (U32)UINT(args[idx++]);
            U32 len  = (U32)UINT(args[idx++]);
            n = snprintf(out, end - out, "p %u %u", addr, len);
            break;
        }
        default:
            n = snprintf(out, end - out, "%c?", *p);
            break;
        }
        if (n > 0) out += (n < end - out) ? n : (end - out);
    }
    *out = '\0';
    
    callback(buf);
}


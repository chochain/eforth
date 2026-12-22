#ifndef __EFORTH_SRC_VM_H
#define __EFORTH_SRC_VM_H
#include "config.h"
#include "list.h"       // List class - no dependency to STL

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
typedef  std::recursive_timed_mutex R_MUTEX;
typedef  std::mutex                 MUTEX;
typedef  std::condition_variable    COND_VAR;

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
///====================================================================
///
///> VM context (single task)
///
///@name VM class
///@{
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
#endif // __EFORTH_SRC_VM_H

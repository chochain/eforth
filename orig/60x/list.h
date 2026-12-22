#ifndef __EFORTH_SRC_LIST_H
#define __EFORTH_SRC_LIST_H
#include <type_traits>
#include <stdexcept>

#ifndef _INLINE_
#define _INLINE_        __attribute__((always_inline))
#endif  // _INLINE_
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
        if (N && !raw) {
            throw std::bad_alloc();                  /// * allocation error
        }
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
#endif // __EFORTH_SRC_LIST_H

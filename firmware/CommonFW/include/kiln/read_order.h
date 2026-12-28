// read_order.h -- "read the stamp first, then the clock".
//
// An age is computed as `now - stamp`. When the stamp is written by another task, core or interrupt, the stamp
// must be read BEFORE the clock: the other way round a write that lands between the two reads makes the stamp
// newer than `now`, the unsigned age wraps to ~49 days and a healthy peer reads as dead. Put KILN_READ_ORDER_FENCE()
// between the two reads so neither the compiler nor the other core's store order can swap them.
#ifndef KILN_READ_ORDER_H
#define KILN_READ_ORDER_H

#if defined(_MSC_VER)
#include <intrin.h>
#define KILN_READ_ORDER_FENCE() _ReadWriteBarrier()
#else
#define KILN_READ_ORDER_FENCE() __atomic_thread_fence(__ATOMIC_SEQ_CST)
#endif

#endif

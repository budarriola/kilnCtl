#include "../drivers/persist/kiln_cfg_swap_worker.c"
int t_run_swap(int32_t id) { swap_job_t j; memset(&j, 0, sizeof(j)); j.target_id = id; (void)safety_cfg_writer_try_claim(SAFETY_CFG_WRITER_SWAP); s_lock = (SemaphoreHandle_t)1; run_swap_job(&j); printf("swap state=%d diverged=%d reason=%s\n", (int)s_state, (int)s_diverged, s_reason); return (int)s_state; }
int g_stub_queue_ring_enabled, g_stub_queue_ring_capacity, g_stub_queue_ring_count, g_stub_queue_ring_head, g_stub_queue_send_calls;
unsigned char g_stub_queue_ring[TEST_STUB_QUEUE_RING_MAX_CAPACITY][256];
unsigned long g_stub_queue_ring_item_len[TEST_STUB_QUEUE_RING_MAX_CAPACITY];
unsigned char g_stub_last_queue_item[256];
#include "safety_cfg_write.h"
bool safety_cfg_write_set_and_confirm_f32_blocking(SafetyLinkClass *l, uint16_t id, float v, char *r, size_t rn, safety_ceiling_refusal_class_t *k)
{ (void)l; (void)id; (void)v; (void)r; (void)rn; (void)k; return true; }

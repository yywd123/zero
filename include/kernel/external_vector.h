#pragma once

#define EXTERNAL_VECTOR_DYNAMIC_FIRST UINT8_C(0x40)
#define EXTERNAL_VECTOR_DYNAMIC_LAST UINT8_C(0x7f)

int external_vector_allocate(uint8_t *out_vector);
int external_vector_cancel(uint8_t vector);
int external_vector_retire(uint8_t vector);

#ifdef ZERO_HOST_TEST
void external_vector_test_reset(void);
void external_vector_test_fail_release_once(int error);
#endif

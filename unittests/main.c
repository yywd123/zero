#include <stdio.h>
#include <assert.h>

#include <kernel_meta.h>

int memutils_test(int argc, char **argv);
int bitmap_test(int argc, char **argv);
int buddy_test(int argc, char **argv);

int main(int argc, char **argv) {
	printf("unit tests for zero(%s)\n", kmeta_get_build_triple());
	assert(memutils_test(argc, argv) == 0);
	assert(bitmap_test(argc, argv) == 0);
	assert(buddy_test(argc, argv) == 0);
	printf("unit tests end\n");
	return 0;
}

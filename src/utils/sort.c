static void __sort_swap(uint8_t *a, uint8_t *b, size_t size) {
	while(size--) {
		uint8_t tmp = *a;
		*a++ = *b;
		*b++ = tmp;
	}
}

void sort(void *base, size_t nmemb, size_t size, bool reverse,
					bool (*cmp_gt)(const void *, const void *)) {
	if(nmemb <= 1 || size == 0)
		return;

	uint8_t *p = (uint8_t *)base;

	for (size_t i = 0; i < nmemb - 1; i++) {
		int swapped = 0;
		for(size_t j = 0; j < nmemb - i - 1; j++) {
			if(reverse == !cmp_gt(p + j * size, p + (j + 1) * size)) {
				__sort_swap(p + j * size, p + (j + 1) * size, size);
			}
		}

		if(!swapped) break;
	}
}
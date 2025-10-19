static void __sort_swap(char *a, char *b, size_t size) {
	while(size--) {
		char tmp = *a;
		*a++ = *b;
		*b++ = tmp;
	}
}

void sort(void *base, size_t nmemb, size_t size, int reverse,
					 int (*cmp_gt)(const void *, const void *)) {
	if(nmemb <= 1 || size == 0)
		return;
	
	reverse = !!reverse;

	for (size_t i = 0; i < nmemb - 1; i++) {
		// int swapped = 0;
	  for (size_t j = 0; j < nmemb - i - 1; j++) {
	    if (!reverse == !!cmp_gt(base + j * size, base + (j + 1) * size)) {
				__sort_swap(base + j * size, base + (j + 1) * size, size);
			}
	  }

	  // if(!swapped)
		// 	break;
	}
}
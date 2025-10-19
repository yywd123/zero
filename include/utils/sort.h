#pragma once

//	从小到大排序
void sort(void *base, size_t nmemb, size_t size, int reverse,
					 int (*cmp_gt)(const void *, const void *));
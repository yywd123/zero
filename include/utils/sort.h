#pragma once

/* reverse=false 升序，reverse=true 降序；cmp_gt 在左值大于右值时返回 true。 */
void sort(void *base, size_t nmemb, size_t size, bool reverse,
					bool (*cmp_gt)(const void *, const void *));

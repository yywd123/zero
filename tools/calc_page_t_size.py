MEM_4K = 4096
size_per_page = int(input("sizeof(page_t)="))
page_per_gb = 1024 ** 3 / MEM_4K
usage_per_byte = size_per_page / MEM_4K

print("Per byte usage=" + str(usage_per_byte * 100) + "%")
print("Per 1KB usage=" + str(usage_per_byte * 1024) + "B")
print("Per 1MB usage=" + str(usage_per_byte * 1024) + "KB")
print("Per 1GB usage=" + str(usage_per_byte * 1024) + "MB")
for order in range(0, 6):
  gb = 2 ** order
  page_t_size = size_per_page * page_per_gb * gb
  print(
      f"When total memory is {gb}GB, page_t uses {int(page_t_size)}bytes({int((page_t_size + MEM_4K - 1) / MEM_4K)}pages, {page_t_size / (1024 ** 2)}MB)")

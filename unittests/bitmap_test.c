#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include "utils/bitmap.h"

// 测试辅助函数：创建位图
bitmap_t *create_bitmap(size_t size) {
    bitmap_t *bitmap = (bitmap_t *)malloc(BITMAP_SIZE(size));
    bitmap->size = size;
    memset(bitmap->data, 0, (size + 7) / 8);  // 初始化为0
    return bitmap;
}

// 测试辅助函数：销毁位图
void destroy_bitmap(bitmap_t *bitmap) {
    free(bitmap);
}

// 测试单个位的设置和检查
void test_single_bit() {
    bitmap_t *bitmap = create_bitmap(64);
    
    // 测试设置单个位
    assert(bitmap_set(bitmap, 0, 1, true) == 1);
    assert(bitmap_is_all_set_as(bitmap, 0, 1, true) == 1);
    assert(bitmap_is_any_set_as(bitmap, 0, 1, true) == 1);
    
    // 测试清除单个位
    assert(bitmap_set(bitmap, 0, 1, false) == 1);
    assert(bitmap_is_all_set_as(bitmap, 0, 1, false) == 1);
    assert(bitmap_is_any_set_as(bitmap, 0, 1, false) == 1);
    
    destroy_bitmap(bitmap);
}

// 测试跨字节的位操作
void test_cross_byte() {
    bitmap_t *bitmap = create_bitmap(64);
    
    // 测试设置跨字节的位
    assert(bitmap_set(bitmap, 6, 4, true) == 1);
    assert(bitmap_is_all_set_as(bitmap, 6, 4, true) == 1);
    assert(bitmap_is_any_set_as(bitmap, 6, 4, false) == 0);
    
    // 测试清除跨字节的位
    assert(bitmap_set(bitmap, 6, 4, false) == 1);
    assert(bitmap_is_all_set_as(bitmap, 6, 4, false) == 1);
    assert(bitmap_is_any_set_as(bitmap, 6, 4, true) == 0);
    
    destroy_bitmap(bitmap);
}

// 测试边界条件
void test_boundary_conditions() {
    bitmap_t *bitmap = create_bitmap(64);
    
    // 测试边界设置
    assert(bitmap_set(bitmap, 63, 1, true) == 1);
    assert(bitmap_is_all_set_as(bitmap, 63, 1, true) == 1);
    
    // 测试超出边界
    assert(bitmap_set(bitmap, 63, 2, true) == -1);
    assert(bitmap_is_all_set_as(bitmap, 63, 2, true) == -1);
    
    // 测试count为0的情况
    assert(bitmap_set(bitmap, 0, 0, true) == 0);
    assert(bitmap_is_all_set_as(bitmap, 0, 0, true) == 0);
    assert(bitmap_is_any_set_as(bitmap, 0, 0, true) == 0);
    
    destroy_bitmap(bitmap);
}

// 测试大块内存操作
void test_large_blocks() {
    bitmap_t *bitmap = create_bitmap(256);
    
    // 测试设置大块内存
    assert(bitmap_set(bitmap, 0, 128, true) == 1);
    assert(bitmap_is_all_set_as(bitmap, 0, 128, true) == 1);
    assert(bitmap_is_any_set_as(bitmap, 0, 128, false) == 0);
    
    // 测试清除大块内存
    assert(bitmap_set(bitmap, 0, 128, false) == 1);
    assert(bitmap_is_all_set_as(bitmap, 0, 128, false) == 1);
    assert(bitmap_is_any_set_as(bitmap, 0, 128, true) == 0);
    
    destroy_bitmap(bitmap);
}

int bitmap_test(int argc, char **argv) {
    printf("开始执行bitmap单元测试...\n");
    
    test_single_bit();
    printf("单个位操作测试通过\n");
    
    test_cross_byte();
    printf("跨字节操作测试通过\n");
    
    test_boundary_conditions();
    printf("边界条件测试通过\n");
    
    test_large_blocks();
    printf("大块内存操作测试通过\n");
    
    printf("所有测试用例执行完毕\n");
    return 0;
}

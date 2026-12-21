#include <stdio.h>

int main(void) {
    long long sum = 0;
    for (int i = 0; i < 100000000; i++) {
        sum += i % 97;
    }
    printf("sum: %lld\n", sum);
    return 0;
}
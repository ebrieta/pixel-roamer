#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#define PSTR(x) x
#define sprintf_P sprintf
#ifdef __cplusplus
class Print {public:virtual ~Print(){};virtual size_t write(uint8_t){return 1;} int printf_P(const char*,...){return 0;}};
struct TestSerial:Print {void flush(){}};
inline TestSerial Serial;
#endif

#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <time.h>
#include <string>
struct FakeSerial {
  std::string output;
  void print(const char* s){output+=s;}
  void println(const char* s){output+=s;output+="\n";}
  template<class... Args> void printf(const char*,Args...){}
  size_t write(const uint8_t* p,size_t n){output.append((const char*)p,n);return n;}
};
extern FakeSerial Serial,Serial1;

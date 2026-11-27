#include "control_key.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>
int main(){
    for(char c='a';c<='z';c++){
        assert(controls::lowerLetter(c)==c);
        assert(controls::lowerLetter(char(c-'a'+'A'))==c);
    }
    for(char c: {';',',','/','.','+','-','[',']','0'})assert(controls::lowerLetter(c)==c);
    puts("PASS controls: lower/uppercase letters, punctuation unchanged");
}

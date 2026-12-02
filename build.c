#include <stdio.h>
#include <stdlib.h>

#ifdef _WIN32
#define TEST_EXE "out\\memory_test.exe"
#define COMPILE_TESTS                                            \
    "cl /nologo /std:c11 /W4 /Zi /Od /I memorymigration\\memory" \
    " /Fo:out\\ /Fd:out\\ /Fe:" TEST_EXE                          \
    " memorymigration\\memory_test\\test_main.c"                 \
    " memorymigration\\memory_test\\bootstrap_test.c"
#else
#endif

int main() { 
    if(system(COMPILE_TESTS)!=0){
        printf("build: compiling the tests failed\n");
        return 1;
    }

    if(!system(TEST_EXE)!=0){
        return 1;
    }
    return 0;
}

# cmake -DIN=file -DOUT=file.h -DNAME=symbol -P embed.cmake : turns a file into a C++ array.
file(READ "${IN}" hex HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
string(REGEX REPLACE "((0x..,)(0x..,)(0x..,)(0x..,)(0x..,)(0x..,)(0x..,)(0x..,))" "\\1\n" bytes "${bytes}")
file(WRITE "${OUT}" "#pragma once\ninline constexpr unsigned char ${NAME}[] = {\n${bytes}\n};\n")

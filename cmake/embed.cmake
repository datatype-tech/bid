# Bundle the native runtime for AOT. This keeps an installed bid relocatable.
file(READ "${INPUT}" data HEX)
string(REGEX REPLACE "([a-f0-9][a-f0-9])" "0x\\1," bytes "${data}")
file(WRITE "${OUTPUT}" "static const unsigned char runtime_archive[] = {\n${bytes}\n};\n")

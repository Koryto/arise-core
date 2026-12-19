// The one source of every link_check_<library> executable (CMakeLists.txt,
// "A library links on its own"). It calls nothing: what is checked is its
// link line, which takes every member of the library and nothing that the
// library does not link itself.
int main() { return 0; }

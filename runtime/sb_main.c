/* storybook-game: the runtime is libstorybook.so beside this program (boot.c sb_host_main), so the whole of it can be
 * prebuilt; the launcher starts this when it cannot load the library itself. */
int sb_host_main(int argc, char **argv);
int main(int argc, char **argv) { return sb_host_main(argc, argv); }

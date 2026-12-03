#include <gtest/gtest.h>
static int g_argc; static char** g_argv; static char** g_envp;
int GetArgc() { return g_argc; }
char** GetArgv() { return g_argv; }
char** GetEnvp() { return g_envp; }
int main(int argc, char** argv, char** envp) {
  g_argc = argc; g_argv = argv; g_envp = envp;
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

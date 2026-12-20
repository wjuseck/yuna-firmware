// newlib stubs (no stdio device; output goes through out() -> USB CDC)
#include <sys/stat.h>
#include <errno.h>
int _close(int f) { (void)f; return -1; }
int _fstat(int f, struct stat* s) { (void)f; s->st_mode = S_IFCHR; return 0; }
int _isatty(int f) { (void)f; return 1; }
int _lseek(int f, int p, int d) { (void)f; (void)p; (void)d; return 0; }
int _read(int f, char* p, int n) { (void)f; (void)p; (void)n; return 0; }
int _write(int f, char* p, int n) { (void)f; (void)p; return n; }
int _kill(int p, int s) { (void)p; (void)s; errno = EINVAL; return -1; }
int _getpid(void) { return 1; }

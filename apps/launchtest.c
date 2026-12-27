// test_host runs this with and without a launch payload.
#include "dessen.h"

int main(void) {
  unsigned char data[3] = {7, 8, 9};
  if (dsn_launch_context((void *)-1, 2) != DSN_ERR_INVALID) return 1;
  int n = dsn_launch_context(data, 1);
  if (n == DSN_ERR_UNAVAILABLE || n == 0) return n;
  if (n != DSN_ERR_TOO_BIG || data[0] != 7) return 2;
  if (dsn_launch_context(data, 2) != 2 || data[0] != 0 || data[1] != 42 || data[2] != 9) return 3;
  if (dsn_launch_context(data, sizeof data) != 0) return 4;
  return 5;
}

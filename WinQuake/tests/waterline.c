// Linux test, build as for swimming.c with -DGLQUAKE.
#include "gl_liquidfx.c"
#include <assert.h>

int main (void)
{
	float idle = PlayerPressDepth (24, 32, 0);
	assert (idle == 8);
	assert (PlayerPressDepth (24, 32, -180) > idle);
	assert (PlayerPressDepth (24, 32, 180) < idle);
	assert (PlayerPressDepth (0, 56, -600) == 0);
	assert (PlayerPressDepth (56, 0, 600) == 0);
	assert (PlayerPressDepth (6, 50, 0) == idle / 2);
	assert (PlayerPressDepth (50, 6, 0) == idle / 2);
	assert (PlayerPressDepth (24, 32, -800) == PlayerPressDepth (24, 32, -240));
	return 0;
}

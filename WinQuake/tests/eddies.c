// Linux test, build as for swimming.c with -DGLQUAKE.
#include "gl_waterblood.c"
#include <assert.h>

#define WIDTH 20

static void Current (int cell, vec3_t v)
{
	v[0] = 24;
	v[1] = v[2] = 0;
	CellFlow (cell, v);
}

int main (void)
{
	int grid[WIDTH * WIDTH], i, side, wall = 8 * WIDTH + 7;
	byte links[WIDTH * WIDTH] = {0};
	vec3_t v;

	wb_size[0] = wb_size[1] = WIDTH;
	wb_size[2] = 1;
	wb_grid = wb_cellat = grid;
	wb_links = links;
	for (i = 0; i < WIDTH * WIDTH; i++)
	{
		grid[i] = i;
		for (side = 0; side < 4; side++)
			if (Beside (i, side) >= 0)
				links[i] |= 1 << side;
	}
	Current (wall, v);
	assert (v[0] == 24 && v[1] == 0);
	// Wall runs north from the middle of an otherwise open channel.
	for (i = wall; i < WIDTH * WIDTH; i += WIDTH)
	{
		links[i] &= ~(1 << 1);
		links[i+1] &= ~1;
	}
	Current (wall, v);
	assert (v[0] == 0 && v[1] < 0);
	Current (wall + 1, v);
	assert (v[0] >= 0 && v[0] < 6 && v[1] < 0);
	Current (wall + 2, v);
	assert (v[0] < 0 && v[1] > 0);
	Current (wall + WIDTH + 1, v);
	assert (v[0] < 6 && v[1] == 0);
	Current (wall + 5, v);
	assert (v[0] == 24 && v[1] == 0);
	v[0] = v[1] = 0;
	v[2] = -24;
	CellFlow (wall, v);
	assert (v[2] == -24 && v[0] == 0 && v[1] == 0);
	return 0;
}

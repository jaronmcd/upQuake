// Linux test, build as for swimming.c with -DGLQUAKE.
#include "gl_ragdoll.c"
#include <assert.h>

int main (void)
{
	static ragdoll_t body;

	// A missile passing through a corpse used to only leave a wound.
	assert (!BreaksCorpse (&body, false, true, 40));
	assert (BreaksCorpse (&body, true, true, 40));
	body.gibbed = true;
	assert (!BreaksCorpse (&body, true, false, 120));
	assert (!BreaksCorpse (&body, true, true, 40));

	body.gibbed = false;
	body.waterdamage = 0;
	assert (!BreaksCorpse (&body, true, false, 45));
	assert (!BreaksCorpse (&body, false, false, 45));
	assert (!BreaksCorpse (&body, true, false, 44));
	assert (BreaksCorpse (&body, true, false, 1));
	assert (!BreaksCorpse (&body, false, false, 89));
	assert (BreaksCorpse (&body, false, false, 90));
	return 0;
}

// Linux test, build as for swimming.c with -DGLQUAKE.
#include "menu.c"
#include <assert.h>

cvar_t r_waterquality, r_enhanced;
static float settings[PRESET_SETTINGS];
static int writes;

void S_LocalSound (char *s) {}
float Cvar_VariableValue (char *name)
{
	int i;
	if (!strcmp (name, "r_enhanced"))
		return r_enhanced.value;
	for (i = 0; i < PRESET_SETTINGS; i++)
		if (!strcmp (name, presetsettings[i].cvar))
			return settings[i];
	assert (0);
	return 0;
}
void Cvar_SetValue (char *name, float value)
{
	int i;
	writes++;
	if (!strcmp (name, "r_waterquality"))
		r_waterquality.value = value;
	if (!strcmp (name, "r_enhanced"))
		r_enhanced.value = value;
	for (i = 0; i < PRESET_SETTINGS; i++)
		if (!strcmp (name, presetsettings[i].cvar))
			settings[i] = value;
}

int main (void)
{
	int i;
	const int above[] = {4, 8, 12, 16}, below[] = {6, 10, 16, 20};
	const int samples[] = {0, 6, 12, 20};
	for (i = 0; i < ENHANCED_ROWS; i++)
		if (enhancedrows[i].cvar && !strcmp (enhancedrows[i].cvar, "r_waterquality"))
			break;
	assert (i < ENHANCED_ROWS && enhancedrows[i].numsteps == 4);
	enhanced_cursor = i;
	r_enhanced.value = 1;
	EnhancedChangePreset (1);
	assert (EnhancedPreset (true) == PRESET_FULL && R_WaterQuality () == WATER_HIGH);
	EnhancedChangePreset (-1);
	assert (EnhancedPreset (true) == PRESET_BALANCED && R_WaterQuality () == WATER_MEDIUM);
	writes = 0;
	M_Enhanced_Change (-1);
	for (i = 0; i < 4; i++)
	{
		assert (R_WaterQuality () == i && R_WaterLightSteps () == samples[i]);
		assert (R_WaterShaftSteps (false) == above[i] && R_WaterShaftSteps (true) == below[i]);
		assert (EnhancedStep (&enhancedrows[enhanced_cursor]) == i);
		M_Enhanced_Change (1);
	}
	assert (writes == 5 && EnhancedPreset (true) == PRESET_CUSTOM);
	assert (R_WaterQuality () == WATER_ULTRA);

	// Classic turns everything off and keeps the player's own settings
	EnhancedChangePreset (1);
	assert (EnhancedPreset (true) == PRESET_FULL);
	EnhancedChangePreset (1);
	assert (EnhancedPreset (true) == PRESET_CLASSIC && !r_enhanced.value && EnhancedPreset (false) == PRESET_FULL);
	Cvar_SetValue ("r_waterquality", WATER_ULTRA);
	EnhancedChangePreset (1);
	assert (EnhancedPreset (true) == PRESET_CUSTOM && r_enhanced.value && R_WaterQuality () == WATER_ULTRA);
	EnhancedChangePreset (-1);
	assert (EnhancedPreset (true) == PRESET_BALANCED);
	EnhancedChangePreset (-1);
	assert (EnhancedPreset (true) == PRESET_CLASSIC);
	EnhancedChangePreset (1);
	assert (EnhancedPreset (true) == PRESET_BALANCED);
	return 0;
}

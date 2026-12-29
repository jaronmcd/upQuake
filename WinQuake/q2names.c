/*
Copyright (C) 1997-2001 Id Software, Inc.
Copyright (C) 2026 the upQuake developers

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/
/*
q2names.c -- what a save calls the functions and moves of Quake II's own game

Written by thirdparty/quake2/names.py.  It has none of the game's headers, so
that nothing need be said here of what each takes but its kind's letter.
*/

#include "q2save.h"

extern void AngleMove_Begin ();
extern void AngleMove_Done ();
extern void AngleMove_Final ();
extern void BecomeExplosion1 ();
extern void BecomeExplosion2 ();
extern void BeginIntermission ();
extern void Boss2MachineGun ();
extern void Boss2Rocket ();
extern void Boss2_CheckAttack ();
extern void BossExplode ();
extern void Chaingun_Fire ();
extern void ChangeWeapon ();
extern void ChaseNext ();
extern void ChasePrev ();
extern void ChickMoan ();
extern void ChickReload ();
extern void ChickRocket ();
extern void ChickSlash ();
extern void Chick_PreAttack1 ();
extern void ClientBegin ();
extern void ClientBeginDeathmatch ();
extern void ClientBeginServerFrame ();
extern void ClientCommand ();
extern void ClientDisconnect ();
extern void ClientEndServerFrame ();
extern void ClientObituary ();
extern void ClipGibVelocity ();
extern void Cmd_Drop_f ();
extern void Cmd_Give_f ();
extern void Cmd_God_f ();
extern void Cmd_Help_f ();
extern void Cmd_InvDrop_f ();
extern void Cmd_InvUse_f ();
extern void Cmd_Inven_f ();
extern void Cmd_Kill_f ();
extern void Cmd_Noclip_f ();
extern void Cmd_Notarget_f ();
extern void Cmd_PlayerList_f ();
extern void Cmd_Players_f ();
extern void Cmd_PutAway_f ();
extern void Cmd_Score_f ();
extern void Cmd_Use_f ();
extern void Cmd_Wave_f ();
extern void Cmd_WeapLast_f ();
extern void Cmd_WeapNext_f ();
extern void Cmd_WeapPrev_f ();
extern void CopyToBodyQue ();
extern void DeathmatchScoreboard ();
extern void DeathmatchScoreboardMessage ();
extern void DoRespawn ();
extern void ED_CallSpawn ();
extern void FacingIdeal ();
extern void FetchClientEntData ();
extern void FindTarget ();
extern void FoundTarget ();
extern void G_CheckChaseStats ();
extern void G_FreeEdict ();
extern void G_InitEdict ();
extern void G_RunEntity ();
extern void G_SetClientEffects ();
extern void G_SetClientEvent ();
extern void G_SetClientFrame ();
extern void G_SetClientSound ();
extern void G_SetSpectatorStats ();
extern void G_SetStats ();
extern void G_TouchSolids ();
extern void G_TouchTriggers ();
extern void G_UseTargets ();
extern void GaldiatorMelee ();
extern void GetChaseTarget ();
extern void GladiatorGun ();
extern void Grenade_Explode ();
extern void Grenade_Touch ();
extern void GunnerFire ();
extern void GunnerGrenade ();
extern void HelpComputer ();
extern void HuntTarget ();
extern void InfantryMachineGun ();
extern void InitTrigger ();
extern void IsFemale ();
extern void IsNeutral ();
extern void Jorg_CheckAttack ();
extern void KillBox ();
extern void Killed ();
extern void LookAtKiller ();
extern void M_CatagorizePosition ();
extern void M_ChangeYaw ();
extern void M_CheckAttack ();
extern void M_CheckBottom ();
extern void M_CheckGround ();
extern void M_FliesOff ();
extern void M_FliesOn ();
extern void M_FlyCheck ();
extern void M_MoveFrame ();
extern void M_ReactToDamage ();
extern void M_SetEffects ();
extern void M_WorldEffects ();
extern void M_droptofloor ();
extern void Machinegun_Fire ();
extern void MakronHyperblaster ();
extern void MakronRailgun ();
extern void MakronSaveloc ();
extern void MakronSpawn ();
extern void MakronToss ();
extern void Makron_CheckAttack ();
extern void MegaHealth_think ();
extern void MoveClientToIntermission ();
extern void Move_Begin ();
extern void Move_Done ();
extern void Move_Final ();
extern void NoAmmoWeaponChange ();
extern void P_DamageFeedback ();
extern void P_FallingDamage ();
extern void PutClientInServer ();
extern void Quake3_MissileThink ();
extern void Quake3_MissileTouch ();
extern void Quake_Falling ();
extern void Quake_GrenadeThink ();
extern void Quake_GrenadeTouch ();
extern void Quake_RocketTouch ();
extern void Quake_SpikeTouch ();
extern void Quake_Weapon ();
extern void SP_CreateCoopSpots ();
extern void SP_FixCoopSpots ();
extern void SP_func_areaportal ();
extern void SP_func_button ();
extern void SP_func_clock ();
extern void SP_func_conveyor ();
extern void SP_func_door ();
extern void SP_func_door_rotating ();
extern void SP_func_door_secret ();
extern void SP_func_explosive ();
extern void SP_func_killbox ();
extern void SP_func_object ();
extern void SP_func_plat ();
extern void SP_func_rotating ();
extern void SP_func_timer ();
extern void SP_func_train ();
extern void SP_func_wall ();
extern void SP_func_water ();
extern void SP_info_notnull ();
extern void SP_info_null ();
extern void SP_info_player_coop ();
extern void SP_info_player_deathmatch ();
extern void SP_info_player_start ();
extern void SP_item_health ();
extern void SP_item_health_large ();
extern void SP_item_health_mega ();
extern void SP_item_health_small ();
extern void SP_light ();
extern void SP_light_mine1 ();
extern void SP_light_mine2 ();
extern void SP_misc_actor ();
extern void SP_misc_banner ();
extern void SP_misc_bigviper ();
extern void SP_misc_blackhole ();
extern void SP_misc_deadsoldier ();
extern void SP_misc_easterchick ();
extern void SP_misc_easterchick2 ();
extern void SP_misc_eastertank ();
extern void SP_misc_explobox ();
extern void SP_misc_gib_arm ();
extern void SP_misc_gib_head ();
extern void SP_misc_gib_leg ();
extern void SP_misc_insane ();
extern void SP_misc_satellite_dish ();
extern void SP_misc_strogg_ship ();
extern void SP_misc_teleporter ();
extern void SP_misc_teleporter_dest ();
extern void SP_misc_viper ();
extern void SP_misc_viper_bomb ();
extern void SP_monster_berserk ();
extern void SP_monster_boss2 ();
extern void SP_monster_boss3_stand ();
extern void SP_monster_brain ();
extern void SP_monster_chick ();
extern void SP_monster_commander_body ();
extern void SP_monster_flipper ();
extern void SP_monster_floater ();
extern void SP_monster_flyer ();
extern void SP_monster_gladiator ();
extern void SP_monster_gunner ();
extern void SP_monster_hover ();
extern void SP_monster_infantry ();
extern void SP_monster_jorg ();
extern void SP_monster_makron ();
extern void SP_monster_medic ();
extern void SP_monster_mutant ();
extern void SP_monster_parasite ();
extern void SP_monster_soldier ();
extern void SP_monster_soldier_light ();
extern void SP_monster_soldier_ss ();
extern void SP_monster_soldier_x ();
extern void SP_monster_supertank ();
extern void SP_monster_tank ();
extern void SP_path_corner ();
extern void SP_point_combat ();
extern void SP_target_actor ();
extern void SP_target_blaster ();
extern void SP_target_changelevel ();
extern void SP_target_character ();
extern void SP_target_crosslevel_target ();
extern void SP_target_crosslevel_trigger ();
extern void SP_target_earthquake ();
extern void SP_target_explosion ();
extern void SP_target_goal ();
extern void SP_target_help ();
extern void SP_target_laser ();
extern void SP_target_lightramp ();
extern void SP_target_secret ();
extern void SP_target_spawner ();
extern void SP_target_speaker ();
extern void SP_target_splash ();
extern void SP_target_string ();
extern void SP_target_temp_entity ();
extern void SP_trigger_always ();
extern void SP_trigger_counter ();
extern void SP_trigger_elevator ();
extern void SP_trigger_gravity ();
extern void SP_trigger_hurt ();
extern void SP_trigger_key ();
extern void SP_trigger_monsterjump ();
extern void SP_trigger_multiple ();
extern void SP_trigger_once ();
extern void SP_trigger_push ();
extern void SP_trigger_relay ();
extern void SP_turret_base ();
extern void SP_turret_breach ();
extern void SP_turret_driver ();
extern void SP_viewthing ();
extern void SP_worldspawn ();
extern void SV_AddGravity ();
extern void SV_AddRotationalFriction ();
extern void SV_CalcBlend ();
extern void SV_CalcGunOffset ();
extern void SV_CalcViewOffset ();
extern void SV_CheckVelocity ();
extern void SV_FixCheckBottom ();
extern void SV_NewChaseDir ();
extern void SV_Physics_Noclip ();
extern void SV_Physics_None ();
extern void SV_Physics_Pusher ();
extern void SV_Physics_Step ();
extern void SV_Physics_Toss ();
extern void SV_RunThink ();
extern void TH_viewthing ();
extern void TankBlaster ();
extern void TankMachineGun ();
extern void TankRocket ();
extern void TankStrike ();
extern void Think_AccelMove ();
extern void Think_Boss3Stand ();
extern void Think_CalcMoveSpeed ();
extern void Think_Delay ();
extern void Think_SpawnDoorTrigger ();
extern void Think_Weapon ();
extern void TossClientWeapon ();
extern void Touch_DoorTrigger ();
extern void Touch_Item ();
extern void Touch_Multi ();
extern void Touch_Plat_Center ();
extern void TreadSound ();
extern void UpdateChaseCam ();
extern void Use_Areaportal ();
extern void Use_Boss3 ();
extern void Use_Item ();
extern void Use_Multi ();
extern void Use_Plat ();
extern void Use_Target_Help ();
extern void Use_Target_Speaker ();
extern void Use_Target_Tent ();
extern void ValidateSelectedItem ();
extern void Weapon_BFG ();
extern void Weapon_Blaster ();
extern void Weapon_Blaster_Fire ();
extern void Weapon_Chaingun ();
extern void Weapon_Grenade ();
extern void Weapon_GrenadeLauncher ();
extern void Weapon_HyperBlaster ();
extern void Weapon_HyperBlaster_Fire ();
extern void Weapon_Machinegun ();
extern void Weapon_Railgun ();
extern void Weapon_RocketLauncher ();
extern void Weapon_RocketLauncher_Fire ();
extern void Weapon_Shotgun ();
extern void Weapon_SuperShotgun ();
extern void actorMachineGun ();
extern void actor_attack ();
extern void actor_dead ();
extern void actor_die ();
extern void actor_fire ();
extern void actor_pain ();
extern void actor_run ();
extern void actor_stand ();
extern void actor_use ();
extern void actor_walk ();
extern void ai_run_melee ();
extern void ai_run_missile ();
extern void barrel_delay ();
extern void barrel_explode ();
extern void barrel_touch ();
extern void berserk_attack_club ();
extern void berserk_attack_spike ();
extern void berserk_dead ();
extern void berserk_die ();
extern void berserk_fidget ();
extern void berserk_melee ();
extern void berserk_pain ();
extern void berserk_run ();
extern void berserk_search ();
extern void berserk_sight ();
extern void berserk_stand ();
extern void berserk_strike ();
extern void berserk_swing ();
extern void berserk_walk ();
extern void bfg_explode ();
extern void bfg_think ();
extern void bfg_touch ();
extern void blaster_touch ();
extern void body_die ();
extern void boss2_attack ();
extern void boss2_attack_mg ();
extern void boss2_dead ();
extern void boss2_die ();
extern void boss2_firebullet_left ();
extern void boss2_firebullet_right ();
extern void boss2_pain ();
extern void boss2_reattack_mg ();
extern void boss2_run ();
extern void boss2_search ();
extern void boss2_stand ();
extern void boss2_walk ();
extern void brain_chest_closed ();
extern void brain_chest_open ();
extern void brain_dead ();
extern void brain_die ();
extern void brain_dodge ();
extern void brain_duck_down ();
extern void brain_duck_hold ();
extern void brain_duck_up ();
extern void brain_hit_left ();
extern void brain_hit_right ();
extern void brain_idle ();
extern void brain_melee ();
extern void brain_pain ();
extern void brain_run ();
extern void brain_search ();
extern void brain_sight ();
extern void brain_stand ();
extern void brain_swing_left ();
extern void brain_swing_right ();
extern void brain_tentacle_attack ();
extern void brain_walk ();
extern void button_done ();
extern void button_fire ();
extern void button_killed ();
extern void button_return ();
extern void button_touch ();
extern void button_use ();
extern void button_wait ();
extern void chick_attack ();
extern void chick_attack1 ();
extern void chick_dead ();
extern void chick_die ();
extern void chick_dodge ();
extern void chick_duck_down ();
extern void chick_duck_hold ();
extern void chick_duck_up ();
extern void chick_fidget ();
extern void chick_melee ();
extern void chick_pain ();
extern void chick_rerocket ();
extern void chick_reslash ();
extern void chick_run ();
extern void chick_sight ();
extern void chick_slash ();
extern void chick_stand ();
extern void chick_walk ();
extern void commander_body_drop ();
extern void commander_body_think ();
extern void commander_body_use ();
extern void debris_die ();
extern void door_blocked ();
extern void door_go_down ();
extern void door_go_up ();
extern void door_hit_bottom ();
extern void door_hit_top ();
extern void door_killed ();
extern void door_secret_blocked ();
extern void door_secret_die ();
extern void door_secret_done ();
extern void door_secret_move1 ();
extern void door_secret_move2 ();
extern void door_secret_move3 ();
extern void door_secret_move4 ();
extern void door_secret_move5 ();
extern void door_secret_move6 ();
extern void door_secret_use ();
extern void door_touch ();
extern void door_use ();
extern void drop_make_touchable ();
extern void drop_temp_touch ();
extern void droptofloor ();
extern void flipper_bite ();
extern void flipper_dead ();
extern void flipper_die ();
extern void flipper_melee ();
extern void flipper_pain ();
extern void flipper_preattack ();
extern void flipper_run ();
extern void flipper_run_loop ();
extern void flipper_sight ();
extern void flipper_stand ();
extern void flipper_start_run ();
extern void flipper_walk ();
extern void floater_attack ();
extern void floater_dead ();
extern void floater_die ();
extern void floater_fire_blaster ();
extern void floater_idle ();
extern void floater_melee ();
extern void floater_pain ();
extern void floater_run ();
extern void floater_sight ();
extern void floater_stand ();
extern void floater_walk ();
extern void floater_wham ();
extern void floater_zap ();
extern void flyer_attack ();
extern void flyer_check_melee ();
extern void flyer_die ();
extern void flyer_fireleft ();
extern void flyer_fireright ();
extern void flyer_idle ();
extern void flyer_loop_melee ();
extern void flyer_melee ();
extern void flyer_nextmove ();
extern void flyer_pain ();
extern void flyer_pop_blades ();
extern void flyer_run ();
extern void flyer_setstart ();
extern void flyer_sight ();
extern void flyer_slash_left ();
extern void flyer_slash_right ();
extern void flyer_stand ();
extern void flyer_start ();
extern void flyer_stop ();
extern void flyer_walk ();
extern void flymonster_start ();
extern void flymonster_start_go ();
extern void func_clock_format_countdown ();
extern void func_clock_reset ();
extern void func_clock_think ();
extern void func_clock_use ();
extern void func_conveyor_use ();
extern void func_explosive_explode ();
extern void func_explosive_spawn ();
extern void func_explosive_use ();
extern void func_object_release ();
extern void func_object_touch ();
extern void func_object_use ();
extern void func_timer_think ();
extern void func_timer_use ();
extern void func_train_find ();
extern void func_wall_use ();
extern void gib_die ();
extern void gib_think ();
extern void gib_touch ();
extern void gladiator_attack ();
extern void gladiator_cleaver_swing ();
extern void gladiator_dead ();
extern void gladiator_die ();
extern void gladiator_idle ();
extern void gladiator_melee ();
extern void gladiator_pain ();
extern void gladiator_run ();
extern void gladiator_search ();
extern void gladiator_sight ();
extern void gladiator_stand ();
extern void gladiator_walk ();
extern void gunner_attack ();
extern void gunner_dead ();
extern void gunner_die ();
extern void gunner_dodge ();
extern void gunner_duck_down ();
extern void gunner_duck_hold ();
extern void gunner_duck_up ();
extern void gunner_fidget ();
extern void gunner_fire_chain ();
extern void gunner_idlesound ();
extern void gunner_opengun ();
extern void gunner_pain ();
extern void gunner_refire_chain ();
extern void gunner_run ();
extern void gunner_runandshoot ();
extern void gunner_search ();
extern void gunner_sight ();
extern void gunner_stand ();
extern void gunner_walk ();
extern void hover_attack ();
extern void hover_dead ();
extern void hover_deadthink ();
extern void hover_die ();
extern void hover_fire_blaster ();
extern void hover_pain ();
extern void hover_reattack ();
extern void hover_run ();
extern void hover_search ();
extern void hover_sight ();
extern void hover_stand ();
extern void hover_start_attack ();
extern void hover_walk ();
extern void hurt_touch ();
extern void hurt_use ();
extern void infantry_attack ();
extern void infantry_cock_gun ();
extern void infantry_dead ();
extern void infantry_die ();
extern void infantry_dodge ();
extern void infantry_duck_down ();
extern void infantry_duck_hold ();
extern void infantry_duck_up ();
extern void infantry_fidget ();
extern void infantry_fire ();
extern void infantry_pain ();
extern void infantry_run ();
extern void infantry_sight ();
extern void infantry_smack ();
extern void infantry_stand ();
extern void infantry_swing ();
extern void infantry_walk ();
extern void insane_checkdown ();
extern void insane_checkup ();
extern void insane_cross ();
extern void insane_dead ();
extern void insane_die ();
extern void insane_fist ();
extern void insane_moan ();
extern void insane_onground ();
extern void insane_pain ();
extern void insane_run ();
extern void insane_scream ();
extern void insane_shake ();
extern void insane_stand ();
extern void insane_walk ();
extern void jorgBFG ();
extern void jorg_attack ();
extern void jorg_attack1 ();
extern void jorg_dead ();
extern void jorg_death_hit ();
extern void jorg_die ();
extern void jorg_firebullet ();
extern void jorg_firebullet_left ();
extern void jorg_firebullet_right ();
extern void jorg_idle ();
extern void jorg_pain ();
extern void jorg_reattack1 ();
extern void jorg_run ();
extern void jorg_search ();
extern void jorg_stand ();
extern void jorg_step_left ();
extern void jorg_step_right ();
extern void jorg_walk ();
extern void light_use ();
extern void makronBFG ();
extern void makron_attack ();
extern void makron_brainsplorch ();
extern void makron_dead ();
extern void makron_die ();
extern void makron_hit ();
extern void makron_pain ();
extern void makron_popup ();
extern void makron_prerailgun ();
extern void makron_run ();
extern void makron_sight ();
extern void makron_stand ();
extern void makron_step_left ();
extern void makron_step_right ();
extern void makron_taunt ();
extern void makron_torso ();
extern void makron_torso_think ();
extern void makron_walk ();
extern void medic_attack ();
extern void medic_cable_attack ();
extern void medic_checkattack ();
extern void medic_continue ();
extern void medic_dead ();
extern void medic_die ();
extern void medic_dodge ();
extern void medic_duck_down ();
extern void medic_duck_hold ();
extern void medic_duck_up ();
extern void medic_fire_blaster ();
extern void medic_hook_launch ();
extern void medic_hook_retract ();
extern void medic_idle ();
extern void medic_pain ();
extern void medic_run ();
extern void medic_search ();
extern void medic_sight ();
extern void medic_stand ();
extern void medic_walk ();
extern void misc_banner_think ();
extern void misc_blackhole_think ();
extern void misc_blackhole_use ();
extern void misc_deadsoldier_die ();
extern void misc_easterchick2_think ();
extern void misc_easterchick_think ();
extern void misc_eastertank_think ();
extern void misc_satellite_dish_think ();
extern void misc_satellite_dish_use ();
extern void misc_strogg_ship_use ();
extern void misc_viper_bomb_prethink ();
extern void misc_viper_bomb_touch ();
extern void misc_viper_bomb_use ();
extern void misc_viper_use ();
extern void monster_death_use ();
extern void monster_start ();
extern void monster_start_go ();
extern void monster_think ();
extern void monster_triggered_spawn ();
extern void monster_triggered_spawn_use ();
extern void monster_triggered_start ();
extern void monster_use ();
extern void multi_trigger ();
extern void multi_wait ();
extern void mutant_check_jump ();
extern void mutant_check_landing ();
extern void mutant_check_melee ();
extern void mutant_check_refire ();
extern void mutant_checkattack ();
extern void mutant_dead ();
extern void mutant_die ();
extern void mutant_hit_left ();
extern void mutant_hit_right ();
extern void mutant_idle ();
extern void mutant_idle_loop ();
extern void mutant_jump ();
extern void mutant_jump_takeoff ();
extern void mutant_jump_touch ();
extern void mutant_melee ();
extern void mutant_pain ();
extern void mutant_run ();
extern void mutant_search ();
extern void mutant_sight ();
extern void mutant_stand ();
extern void mutant_step ();
extern void mutant_swing ();
extern void mutant_walk ();
extern void mutant_walk_loop ();
extern void parasite_attack ();
extern void parasite_dead ();
extern void parasite_die ();
extern void parasite_do_fidget ();
extern void parasite_drain_attack ();
extern void parasite_end_fidget ();
extern void parasite_idle ();
extern void parasite_launch ();
extern void parasite_pain ();
extern void parasite_reel_in ();
extern void parasite_refidget ();
extern void parasite_run ();
extern void parasite_scratch ();
extern void parasite_search ();
extern void parasite_sight ();
extern void parasite_stand ();
extern void parasite_start_run ();
extern void parasite_start_walk ();
extern void parasite_tap ();
extern void parasite_walk ();
extern void path_corner_touch ();
extern void plat_blocked ();
extern void plat_go_down ();
extern void plat_go_up ();
extern void plat_hit_bottom ();
extern void plat_hit_top ();
extern void plat_spawn_inside_trigger ();
extern void player_die ();
extern void player_pain ();
extern void point_combat_touch ();
extern void respawn ();
extern void rocket_touch ();
extern void rotating_blocked ();
extern void rotating_touch ();
extern void rotating_use ();
extern void soldier_attack ();
extern void soldier_attack1_refire1 ();
extern void soldier_attack1_refire2 ();
extern void soldier_attack2_refire1 ();
extern void soldier_attack2_refire2 ();
extern void soldier_attack3_refire ();
extern void soldier_attack6_refire ();
extern void soldier_cock ();
extern void soldier_dead ();
extern void soldier_die ();
extern void soldier_dodge ();
extern void soldier_duck_down ();
extern void soldier_duck_hold ();
extern void soldier_duck_up ();
extern void soldier_fire1 ();
extern void soldier_fire2 ();
extern void soldier_fire3 ();
extern void soldier_fire4 ();
extern void soldier_fire6 ();
extern void soldier_fire7 ();
extern void soldier_fire8 ();
extern void soldier_idle ();
extern void soldier_pain ();
extern void soldier_run ();
extern void soldier_sight ();
extern void soldier_stand ();
extern void soldier_walk ();
extern void soldier_walk1_random ();
extern void spectator_respawn ();
extern void supertankMachineGun ();
extern void supertankRocket ();
extern void supertank_attack ();
extern void supertank_dead ();
extern void supertank_die ();
extern void supertank_forward ();
extern void supertank_pain ();
extern void supertank_reattack1 ();
extern void supertank_run ();
extern void supertank_search ();
extern void supertank_stand ();
extern void supertank_walk ();
extern void swimmonster_start ();
extern void swimmonster_start_go ();
extern void tank_attack ();
extern void tank_dead ();
extern void tank_die ();
extern void tank_doattack_rocket ();
extern void tank_footstep ();
extern void tank_idle ();
extern void tank_pain ();
extern void tank_poststrike ();
extern void tank_reattack_blaster ();
extern void tank_refire_rocket ();
extern void tank_run ();
extern void tank_sight ();
extern void tank_stand ();
extern void tank_thud ();
extern void tank_walk ();
extern void tank_windup ();
extern void target_actor_touch ();
extern void target_crosslevel_target_think ();
extern void target_earthquake_think ();
extern void target_earthquake_use ();
extern void target_explosion_explode ();
extern void target_laser_off ();
extern void target_laser_on ();
extern void target_laser_start ();
extern void target_laser_think ();
extern void target_laser_use ();
extern void target_lightramp_think ();
extern void target_lightramp_use ();
extern void target_string_use ();
extern void teleporter_touch ();
extern void train_blocked ();
extern void train_next ();
extern void train_resume ();
extern void train_use ();
extern void train_wait ();
extern void trigger_counter_use ();
extern void trigger_crosslevel_trigger_use ();
extern void trigger_elevator_init ();
extern void trigger_elevator_use ();
extern void trigger_enable ();
extern void trigger_gravity_touch ();
extern void trigger_key_use ();
extern void trigger_monsterjump_touch ();
extern void trigger_push_touch ();
extern void trigger_relay_use ();
extern void turret_blocked ();
extern void turret_breach_finish_init ();
extern void turret_breach_fire ();
extern void turret_breach_think ();
extern void turret_driver_die ();
extern void turret_driver_link ();
extern void turret_driver_think ();
extern void use_killbox ();
extern void use_target_blaster ();
extern void use_target_changelevel ();
extern void use_target_explosion ();
extern void use_target_goal ();
extern void use_target_secret ();
extern void use_target_spawner ();
extern void use_target_splash ();
extern void walkmonster_start ();
extern void walkmonster_start_go ();
extern void weapon_bfg_fire ();
extern void weapon_grenadelauncher_fire ();
extern void weapon_railgun_fire ();
extern void weapon_shotgun_fire ();
extern void weapon_supershotgun_fire ();

extern int actor_move_attack;
extern int actor_move_death1;
extern int actor_move_death2;
extern int actor_move_flipoff;
extern int actor_move_pain1;
extern int actor_move_pain2;
extern int actor_move_pain3;
extern int actor_move_run;
extern int actor_move_stand;
extern int actor_move_taunt;
extern int actor_move_walk;
extern int berserk_move_attack_club;
extern int berserk_move_attack_spike;
extern int berserk_move_attack_strike;
extern int berserk_move_death1;
extern int berserk_move_death2;
extern int berserk_move_pain1;
extern int berserk_move_pain2;
extern int berserk_move_run1;
extern int berserk_move_stand;
extern int berserk_move_stand_fidget;
extern int berserk_move_walk;
extern int boss2_move_attack_mg;
extern int boss2_move_attack_post_mg;
extern int boss2_move_attack_pre_mg;
extern int boss2_move_attack_rocket;
extern int boss2_move_death;
extern int boss2_move_fidget;
extern int boss2_move_pain_heavy;
extern int boss2_move_pain_light;
extern int boss2_move_run;
extern int boss2_move_stand;
extern int boss2_move_walk;
extern int brain_move_attack1;
extern int brain_move_attack2;
extern int brain_move_death1;
extern int brain_move_death2;
extern int brain_move_defense;
extern int brain_move_duck;
extern int brain_move_idle;
extern int brain_move_pain1;
extern int brain_move_pain2;
extern int brain_move_pain3;
extern int brain_move_run;
extern int brain_move_stand;
extern int brain_move_walk1;
extern int chick_move_attack1;
extern int chick_move_death1;
extern int chick_move_death2;
extern int chick_move_duck;
extern int chick_move_end_attack1;
extern int chick_move_end_slash;
extern int chick_move_fidget;
extern int chick_move_pain1;
extern int chick_move_pain2;
extern int chick_move_pain3;
extern int chick_move_run;
extern int chick_move_slash;
extern int chick_move_stand;
extern int chick_move_start_attack1;
extern int chick_move_start_run;
extern int chick_move_start_slash;
extern int chick_move_walk;
extern int flipper_move_attack;
extern int flipper_move_death;
extern int flipper_move_pain1;
extern int flipper_move_pain2;
extern int flipper_move_run_loop;
extern int flipper_move_run_start;
extern int flipper_move_stand;
extern int flipper_move_start_run;
extern int flipper_move_walk;
extern int floater_move_activate;
extern int floater_move_attack1;
extern int floater_move_attack2;
extern int floater_move_attack3;
extern int floater_move_death;
extern int floater_move_pain1;
extern int floater_move_pain2;
extern int floater_move_pain3;
extern int floater_move_run;
extern int floater_move_stand1;
extern int floater_move_stand2;
extern int floater_move_walk;
extern int flyer_move_attack2;
extern int flyer_move_bankleft;
extern int flyer_move_bankright;
extern int flyer_move_defense;
extern int flyer_move_end_melee;
extern int flyer_move_loop_melee;
extern int flyer_move_pain1;
extern int flyer_move_pain2;
extern int flyer_move_pain3;
extern int flyer_move_rollleft;
extern int flyer_move_rollright;
extern int flyer_move_run;
extern int flyer_move_stand;
extern int flyer_move_start;
extern int flyer_move_start_melee;
extern int flyer_move_stop;
extern int flyer_move_walk;
extern int gladiator_move_attack_gun;
extern int gladiator_move_attack_melee;
extern int gladiator_move_death;
extern int gladiator_move_pain;
extern int gladiator_move_pain_air;
extern int gladiator_move_run;
extern int gladiator_move_stand;
extern int gladiator_move_walk;
extern int gunner_move_attack_chain;
extern int gunner_move_attack_grenade;
extern int gunner_move_death;
extern int gunner_move_duck;
extern int gunner_move_endfire_chain;
extern int gunner_move_fidget;
extern int gunner_move_fire_chain;
extern int gunner_move_pain1;
extern int gunner_move_pain2;
extern int gunner_move_pain3;
extern int gunner_move_run;
extern int gunner_move_runandshoot;
extern int gunner_move_stand;
extern int gunner_move_walk;
extern int hover_move_attack1;
extern int hover_move_backward;
extern int hover_move_death1;
extern int hover_move_end_attack;
extern int hover_move_forward;
extern int hover_move_land;
extern int hover_move_pain1;
extern int hover_move_pain2;
extern int hover_move_pain3;
extern int hover_move_run;
extern int hover_move_stand;
extern int hover_move_start_attack;
extern int hover_move_stop1;
extern int hover_move_stop2;
extern int hover_move_takeoff;
extern int hover_move_walk;
extern int infantry_move_attack1;
extern int infantry_move_attack2;
extern int infantry_move_death1;
extern int infantry_move_death2;
extern int infantry_move_death3;
extern int infantry_move_duck;
extern int infantry_move_fidget;
extern int infantry_move_pain1;
extern int infantry_move_pain2;
extern int infantry_move_run;
extern int infantry_move_stand;
extern int infantry_move_walk;
extern int insane_move_crawl;
extern int insane_move_crawl_death;
extern int insane_move_crawl_pain;
extern int insane_move_cross;
extern int insane_move_down;
extern int insane_move_downtoup;
extern int insane_move_jumpdown;
extern int insane_move_run_insane;
extern int insane_move_run_normal;
extern int insane_move_runcrawl;
extern int insane_move_stand_death;
extern int insane_move_stand_insane;
extern int insane_move_stand_normal;
extern int insane_move_stand_pain;
extern int insane_move_struggle_cross;
extern int insane_move_uptodown;
extern int insane_move_walk_insane;
extern int insane_move_walk_normal;
extern int jorg_move_attack1;
extern int jorg_move_attack2;
extern int jorg_move_death;
extern int jorg_move_end_attack1;
extern int jorg_move_end_walk;
extern int jorg_move_pain1;
extern int jorg_move_pain2;
extern int jorg_move_pain3;
extern int jorg_move_run;
extern int jorg_move_stand;
extern int jorg_move_start_attack1;
extern int jorg_move_start_walk;
extern int jorg_move_walk;
extern int makron_move_attack3;
extern int makron_move_attack4;
extern int makron_move_attack5;
extern int makron_move_death2;
extern int makron_move_death3;
extern int makron_move_pain4;
extern int makron_move_pain5;
extern int makron_move_pain6;
extern int makron_move_run;
extern int makron_move_sight;
extern int makron_move_stand;
extern int makron_move_walk;
extern int medic_move_attackBlaster;
extern int medic_move_attackCable;
extern int medic_move_attackHyperBlaster;
extern int medic_move_death;
extern int medic_move_duck;
extern int medic_move_pain1;
extern int medic_move_pain2;
extern int medic_move_run;
extern int medic_move_stand;
extern int medic_move_walk;
extern int mutant_move_attack;
extern int mutant_move_death1;
extern int mutant_move_death2;
extern int mutant_move_idle;
extern int mutant_move_jump;
extern int mutant_move_pain1;
extern int mutant_move_pain2;
extern int mutant_move_pain3;
extern int mutant_move_run;
extern int mutant_move_stand;
extern int mutant_move_start_walk;
extern int mutant_move_walk;
extern int parasite_move_break;
extern int parasite_move_death;
extern int parasite_move_drain;
extern int parasite_move_end_fidget;
extern int parasite_move_fidget;
extern int parasite_move_pain1;
extern int parasite_move_run;
extern int parasite_move_stand;
extern int parasite_move_start_fidget;
extern int parasite_move_start_run;
extern int parasite_move_start_walk;
extern int parasite_move_stop_run;
extern int parasite_move_stop_walk;
extern int parasite_move_walk;
extern int soldier_move_attack1;
extern int soldier_move_attack2;
extern int soldier_move_attack3;
extern int soldier_move_attack4;
extern int soldier_move_attack6;
extern int soldier_move_death1;
extern int soldier_move_death2;
extern int soldier_move_death3;
extern int soldier_move_death4;
extern int soldier_move_death5;
extern int soldier_move_death6;
extern int soldier_move_duck;
extern int soldier_move_pain1;
extern int soldier_move_pain2;
extern int soldier_move_pain3;
extern int soldier_move_pain4;
extern int soldier_move_run;
extern int soldier_move_stand1;
extern int soldier_move_stand3;
extern int soldier_move_start_run;
extern int soldier_move_walk1;
extern int soldier_move_walk2;
extern int supertank_move_attack1;
extern int supertank_move_attack2;
extern int supertank_move_attack3;
extern int supertank_move_attack4;
extern int supertank_move_backward;
extern int supertank_move_death;
extern int supertank_move_end_attack1;
extern int supertank_move_forward;
extern int supertank_move_pain1;
extern int supertank_move_pain2;
extern int supertank_move_pain3;
extern int supertank_move_run;
extern int supertank_move_stand;
extern int supertank_move_turn_left;
extern int supertank_move_turn_right;
extern int tank_move_attack_blast;
extern int tank_move_attack_chain;
extern int tank_move_attack_fire_rocket;
extern int tank_move_attack_post_blast;
extern int tank_move_attack_post_rocket;
extern int tank_move_attack_pre_rocket;
extern int tank_move_attack_strike;
extern int tank_move_death;
extern int tank_move_pain1;
extern int tank_move_pain2;
extern int tank_move_pain3;
extern int tank_move_reattack_blast;
extern int tank_move_run;
extern int tank_move_stand;
extern int tank_move_start_run;
extern int tank_move_start_walk;
extern int tank_move_stop_run;
extern int tank_move_stop_walk;
extern int tank_move_walk;

const q2function_t q2functions[] = {
	{"AngleMove_Begin", 't', AngleMove_Begin},
	{"AngleMove_Done", 't', AngleMove_Done},
	{"AngleMove_Final", 't', AngleMove_Final},
	{"BecomeExplosion1", 't', BecomeExplosion1},
	{"BecomeExplosion2", 't', BecomeExplosion2},
	{"BeginIntermission", 't', BeginIntermission},
	{"Boss2MachineGun", 't', Boss2MachineGun},
	{"Boss2Rocket", 't', Boss2Rocket},
	{"Boss2_CheckAttack", 'q', Boss2_CheckAttack},
	{"BossExplode", 't', BossExplode},
	{"Chaingun_Fire", 't', Chaingun_Fire},
	{"ChangeWeapon", 't', ChangeWeapon},
	{"ChaseNext", 't', ChaseNext},
	{"ChasePrev", 't', ChasePrev},
	{"ChickMoan", 't', ChickMoan},
	{"ChickReload", 't', ChickReload},
	{"ChickRocket", 't', ChickRocket},
	{"ChickSlash", 't', ChickSlash},
	{"Chick_PreAttack1", 't', Chick_PreAttack1},
	{"ClientBegin", 't', ClientBegin},
	{"ClientBeginDeathmatch", 't', ClientBeginDeathmatch},
	{"ClientBeginServerFrame", 't', ClientBeginServerFrame},
	{"ClientCommand", 't', ClientCommand},
	{"ClientDisconnect", 't', ClientDisconnect},
	{"ClientEndServerFrame", 't', ClientEndServerFrame},
	{"ClientObituary", 'u', ClientObituary},
	{"ClipGibVelocity", 't', ClipGibVelocity},
	{"Cmd_Drop_f", 't', Cmd_Drop_f},
	{"Cmd_Give_f", 't', Cmd_Give_f},
	{"Cmd_God_f", 't', Cmd_God_f},
	{"Cmd_Help_f", 't', Cmd_Help_f},
	{"Cmd_InvDrop_f", 't', Cmd_InvDrop_f},
	{"Cmd_InvUse_f", 't', Cmd_InvUse_f},
	{"Cmd_Inven_f", 't', Cmd_Inven_f},
	{"Cmd_Kill_f", 't', Cmd_Kill_f},
	{"Cmd_Noclip_f", 't', Cmd_Noclip_f},
	{"Cmd_Notarget_f", 't', Cmd_Notarget_f},
	{"Cmd_PlayerList_f", 't', Cmd_PlayerList_f},
	{"Cmd_Players_f", 't', Cmd_Players_f},
	{"Cmd_PutAway_f", 't', Cmd_PutAway_f},
	{"Cmd_Score_f", 't', Cmd_Score_f},
	{"Cmd_Use_f", 't', Cmd_Use_f},
	{"Cmd_Wave_f", 't', Cmd_Wave_f},
	{"Cmd_WeapLast_f", 't', Cmd_WeapLast_f},
	{"Cmd_WeapNext_f", 't', Cmd_WeapNext_f},
	{"Cmd_WeapPrev_f", 't', Cmd_WeapPrev_f},
	{"CopyToBodyQue", 't', CopyToBodyQue},
	{"DeathmatchScoreboard", 't', DeathmatchScoreboard},
	{"DeathmatchScoreboardMessage", 'o', DeathmatchScoreboardMessage},
	{"DoRespawn", 't', DoRespawn},
	{"ED_CallSpawn", 't', ED_CallSpawn},
	{"FacingIdeal", 'q', FacingIdeal},
	{"FetchClientEntData", 't', FetchClientEntData},
	{"FindTarget", 'q', FindTarget},
	{"FoundTarget", 't', FoundTarget},
	{"G_CheckChaseStats", 't', G_CheckChaseStats},
	{"G_FreeEdict", 't', G_FreeEdict},
	{"G_InitEdict", 't', G_InitEdict},
	{"G_RunEntity", 't', G_RunEntity},
	{"G_SetClientEffects", 't', G_SetClientEffects},
	{"G_SetClientEvent", 't', G_SetClientEvent},
	{"G_SetClientFrame", 't', G_SetClientFrame},
	{"G_SetClientSound", 't', G_SetClientSound},
	{"G_SetSpectatorStats", 't', G_SetSpectatorStats},
	{"G_SetStats", 't', G_SetStats},
	{"G_TouchSolids", 't', G_TouchSolids},
	{"G_TouchTriggers", 't', G_TouchTriggers},
	{"G_UseTargets", 'o', G_UseTargets},
	{"GaldiatorMelee", 't', GaldiatorMelee},
	{"GetChaseTarget", 't', GetChaseTarget},
	{"GladiatorGun", 't', GladiatorGun},
	{"Grenade_Explode", 't', Grenade_Explode},
	{"Grenade_Touch", 'c', Grenade_Touch},
	{"GunnerFire", 't', GunnerFire},
	{"GunnerGrenade", 't', GunnerGrenade},
	{"HelpComputer", 't', HelpComputer},
	{"HuntTarget", 't', HuntTarget},
	{"InfantryMachineGun", 't', InfantryMachineGun},
	{"InitTrigger", 't', InitTrigger},
	{"IsFemale", 'q', IsFemale},
	{"IsNeutral", 'q', IsNeutral},
	{"Jorg_CheckAttack", 'q', Jorg_CheckAttack},
	{"KillBox", 'q', KillBox},
	{"Killed", 'd', Killed},
	{"LookAtKiller", 'u', LookAtKiller},
	{"M_CatagorizePosition", 't', M_CatagorizePosition},
	{"M_ChangeYaw", 't', M_ChangeYaw},
	{"M_CheckAttack", 'q', M_CheckAttack},
	{"M_CheckBottom", 'q', M_CheckBottom},
	{"M_CheckGround", 't', M_CheckGround},
	{"M_FliesOff", 't', M_FliesOff},
	{"M_FliesOn", 't', M_FliesOn},
	{"M_FlyCheck", 't', M_FlyCheck},
	{"M_MoveFrame", 't', M_MoveFrame},
	{"M_ReactToDamage", 'o', M_ReactToDamage},
	{"M_SetEffects", 't', M_SetEffects},
	{"M_WorldEffects", 't', M_WorldEffects},
	{"M_droptofloor", 't', M_droptofloor},
	{"Machinegun_Fire", 't', Machinegun_Fire},
	{"MakronHyperblaster", 't', MakronHyperblaster},
	{"MakronRailgun", 't', MakronRailgun},
	{"MakronSaveloc", 't', MakronSaveloc},
	{"MakronSpawn", 't', MakronSpawn},
	{"MakronToss", 't', MakronToss},
	{"Makron_CheckAttack", 'q', Makron_CheckAttack},
	{"MegaHealth_think", 't', MegaHealth_think},
	{"MoveClientToIntermission", 't', MoveClientToIntermission},
	{"Move_Begin", 't', Move_Begin},
	{"Move_Done", 't', Move_Done},
	{"Move_Final", 't', Move_Final},
	{"NoAmmoWeaponChange", 't', NoAmmoWeaponChange},
	{"P_DamageFeedback", 't', P_DamageFeedback},
	{"P_FallingDamage", 't', P_FallingDamage},
	{"PutClientInServer", 't', PutClientInServer},
	{"Quake3_MissileThink", 't', Quake3_MissileThink},
	{"Quake3_MissileTouch", 'c', Quake3_MissileTouch},
	{"Quake_Falling", 't', Quake_Falling},
	{"Quake_GrenadeThink", 't', Quake_GrenadeThink},
	{"Quake_GrenadeTouch", 'c', Quake_GrenadeTouch},
	{"Quake_RocketTouch", 'c', Quake_RocketTouch},
	{"Quake_SpikeTouch", 'c', Quake_SpikeTouch},
	{"Quake_Weapon", 't', Quake_Weapon},
	{"SP_CreateCoopSpots", 't', SP_CreateCoopSpots},
	{"SP_FixCoopSpots", 't', SP_FixCoopSpots},
	{"SP_func_areaportal", 't', SP_func_areaportal},
	{"SP_func_button", 't', SP_func_button},
	{"SP_func_clock", 't', SP_func_clock},
	{"SP_func_conveyor", 't', SP_func_conveyor},
	{"SP_func_door", 't', SP_func_door},
	{"SP_func_door_rotating", 't', SP_func_door_rotating},
	{"SP_func_door_secret", 't', SP_func_door_secret},
	{"SP_func_explosive", 't', SP_func_explosive},
	{"SP_func_killbox", 't', SP_func_killbox},
	{"SP_func_object", 't', SP_func_object},
	{"SP_func_plat", 't', SP_func_plat},
	{"SP_func_rotating", 't', SP_func_rotating},
	{"SP_func_timer", 't', SP_func_timer},
	{"SP_func_train", 't', SP_func_train},
	{"SP_func_wall", 't', SP_func_wall},
	{"SP_func_water", 't', SP_func_water},
	{"SP_info_notnull", 't', SP_info_notnull},
	{"SP_info_null", 't', SP_info_null},
	{"SP_info_player_coop", 't', SP_info_player_coop},
	{"SP_info_player_deathmatch", 't', SP_info_player_deathmatch},
	{"SP_info_player_start", 't', SP_info_player_start},
	{"SP_item_health", 't', SP_item_health},
	{"SP_item_health_large", 't', SP_item_health_large},
	{"SP_item_health_mega", 't', SP_item_health_mega},
	{"SP_item_health_small", 't', SP_item_health_small},
	{"SP_light", 't', SP_light},
	{"SP_light_mine1", 't', SP_light_mine1},
	{"SP_light_mine2", 't', SP_light_mine2},
	{"SP_misc_actor", 't', SP_misc_actor},
	{"SP_misc_banner", 't', SP_misc_banner},
	{"SP_misc_bigviper", 't', SP_misc_bigviper},
	{"SP_misc_blackhole", 't', SP_misc_blackhole},
	{"SP_misc_deadsoldier", 't', SP_misc_deadsoldier},
	{"SP_misc_easterchick", 't', SP_misc_easterchick},
	{"SP_misc_easterchick2", 't', SP_misc_easterchick2},
	{"SP_misc_eastertank", 't', SP_misc_eastertank},
	{"SP_misc_explobox", 't', SP_misc_explobox},
	{"SP_misc_gib_arm", 't', SP_misc_gib_arm},
	{"SP_misc_gib_head", 't', SP_misc_gib_head},
	{"SP_misc_gib_leg", 't', SP_misc_gib_leg},
	{"SP_misc_insane", 't', SP_misc_insane},
	{"SP_misc_satellite_dish", 't', SP_misc_satellite_dish},
	{"SP_misc_strogg_ship", 't', SP_misc_strogg_ship},
	{"SP_misc_teleporter", 't', SP_misc_teleporter},
	{"SP_misc_teleporter_dest", 't', SP_misc_teleporter_dest},
	{"SP_misc_viper", 't', SP_misc_viper},
	{"SP_misc_viper_bomb", 't', SP_misc_viper_bomb},
	{"SP_monster_berserk", 't', SP_monster_berserk},
	{"SP_monster_boss2", 't', SP_monster_boss2},
	{"SP_monster_boss3_stand", 't', SP_monster_boss3_stand},
	{"SP_monster_brain", 't', SP_monster_brain},
	{"SP_monster_chick", 't', SP_monster_chick},
	{"SP_monster_commander_body", 't', SP_monster_commander_body},
	{"SP_monster_flipper", 't', SP_monster_flipper},
	{"SP_monster_floater", 't', SP_monster_floater},
	{"SP_monster_flyer", 't', SP_monster_flyer},
	{"SP_monster_gladiator", 't', SP_monster_gladiator},
	{"SP_monster_gunner", 't', SP_monster_gunner},
	{"SP_monster_hover", 't', SP_monster_hover},
	{"SP_monster_infantry", 't', SP_monster_infantry},
	{"SP_monster_jorg", 't', SP_monster_jorg},
	{"SP_monster_makron", 't', SP_monster_makron},
	{"SP_monster_medic", 't', SP_monster_medic},
	{"SP_monster_mutant", 't', SP_monster_mutant},
	{"SP_monster_parasite", 't', SP_monster_parasite},
	{"SP_monster_soldier", 't', SP_monster_soldier},
	{"SP_monster_soldier_light", 't', SP_monster_soldier_light},
	{"SP_monster_soldier_ss", 't', SP_monster_soldier_ss},
	{"SP_monster_soldier_x", 't', SP_monster_soldier_x},
	{"SP_monster_supertank", 't', SP_monster_supertank},
	{"SP_monster_tank", 't', SP_monster_tank},
	{"SP_path_corner", 't', SP_path_corner},
	{"SP_point_combat", 't', SP_point_combat},
	{"SP_target_actor", 't', SP_target_actor},
	{"SP_target_blaster", 't', SP_target_blaster},
	{"SP_target_changelevel", 't', SP_target_changelevel},
	{"SP_target_character", 't', SP_target_character},
	{"SP_target_crosslevel_target", 't', SP_target_crosslevel_target},
	{"SP_target_crosslevel_trigger", 't', SP_target_crosslevel_trigger},
	{"SP_target_earthquake", 't', SP_target_earthquake},
	{"SP_target_explosion", 't', SP_target_explosion},
	{"SP_target_goal", 't', SP_target_goal},
	{"SP_target_help", 't', SP_target_help},
	{"SP_target_laser", 't', SP_target_laser},
	{"SP_target_lightramp", 't', SP_target_lightramp},
	{"SP_target_secret", 't', SP_target_secret},
	{"SP_target_spawner", 't', SP_target_spawner},
	{"SP_target_speaker", 't', SP_target_speaker},
	{"SP_target_splash", 't', SP_target_splash},
	{"SP_target_string", 't', SP_target_string},
	{"SP_target_temp_entity", 't', SP_target_temp_entity},
	{"SP_trigger_always", 't', SP_trigger_always},
	{"SP_trigger_counter", 't', SP_trigger_counter},
	{"SP_trigger_elevator", 't', SP_trigger_elevator},
	{"SP_trigger_gravity", 't', SP_trigger_gravity},
	{"SP_trigger_hurt", 't', SP_trigger_hurt},
	{"SP_trigger_key", 't', SP_trigger_key},
	{"SP_trigger_monsterjump", 't', SP_trigger_monsterjump},
	{"SP_trigger_multiple", 't', SP_trigger_multiple},
	{"SP_trigger_once", 't', SP_trigger_once},
	{"SP_trigger_push", 't', SP_trigger_push},
	{"SP_trigger_relay", 't', SP_trigger_relay},
	{"SP_turret_base", 't', SP_turret_base},
	{"SP_turret_breach", 't', SP_turret_breach},
	{"SP_turret_driver", 't', SP_turret_driver},
	{"SP_viewthing", 't', SP_viewthing},
	{"SP_worldspawn", 't', SP_worldspawn},
	{"SV_AddGravity", 't', SV_AddGravity},
	{"SV_AddRotationalFriction", 't', SV_AddRotationalFriction},
	{"SV_CalcBlend", 't', SV_CalcBlend},
	{"SV_CalcGunOffset", 't', SV_CalcGunOffset},
	{"SV_CalcViewOffset", 't', SV_CalcViewOffset},
	{"SV_CheckVelocity", 't', SV_CheckVelocity},
	{"SV_FixCheckBottom", 't', SV_FixCheckBottom},
	{"SV_NewChaseDir", 'g', SV_NewChaseDir},
	{"SV_Physics_Noclip", 't', SV_Physics_Noclip},
	{"SV_Physics_None", 't', SV_Physics_None},
	{"SV_Physics_Pusher", 't', SV_Physics_Pusher},
	{"SV_Physics_Step", 't', SV_Physics_Step},
	{"SV_Physics_Toss", 't', SV_Physics_Toss},
	{"SV_RunThink", 'q', SV_RunThink},
	{"TH_viewthing", 't', TH_viewthing},
	{"TankBlaster", 't', TankBlaster},
	{"TankMachineGun", 't', TankMachineGun},
	{"TankRocket", 't', TankRocket},
	{"TankStrike", 't', TankStrike},
	{"Think_AccelMove", 't', Think_AccelMove},
	{"Think_Boss3Stand", 't', Think_Boss3Stand},
	{"Think_CalcMoveSpeed", 't', Think_CalcMoveSpeed},
	{"Think_Delay", 't', Think_Delay},
	{"Think_SpawnDoorTrigger", 't', Think_SpawnDoorTrigger},
	{"Think_Weapon", 't', Think_Weapon},
	{"TossClientWeapon", 't', TossClientWeapon},
	{"Touch_DoorTrigger", 'c', Touch_DoorTrigger},
	{"Touch_Item", 'c', Touch_Item},
	{"Touch_Multi", 'c', Touch_Multi},
	{"Touch_Plat_Center", 'c', Touch_Plat_Center},
	{"TreadSound", 't', TreadSound},
	{"UpdateChaseCam", 't', UpdateChaseCam},
	{"Use_Areaportal", 'u', Use_Areaportal},
	{"Use_Boss3", 'u', Use_Boss3},
	{"Use_Item", 'u', Use_Item},
	{"Use_Multi", 'u', Use_Multi},
	{"Use_Plat", 'u', Use_Plat},
	{"Use_Target_Help", 'u', Use_Target_Help},
	{"Use_Target_Speaker", 'u', Use_Target_Speaker},
	{"Use_Target_Tent", 'u', Use_Target_Tent},
	{"ValidateSelectedItem", 't', ValidateSelectedItem},
	{"Weapon_BFG", 't', Weapon_BFG},
	{"Weapon_Blaster", 't', Weapon_Blaster},
	{"Weapon_Blaster_Fire", 't', Weapon_Blaster_Fire},
	{"Weapon_Chaingun", 't', Weapon_Chaingun},
	{"Weapon_Grenade", 't', Weapon_Grenade},
	{"Weapon_GrenadeLauncher", 't', Weapon_GrenadeLauncher},
	{"Weapon_HyperBlaster", 't', Weapon_HyperBlaster},
	{"Weapon_HyperBlaster_Fire", 't', Weapon_HyperBlaster_Fire},
	{"Weapon_Machinegun", 't', Weapon_Machinegun},
	{"Weapon_Railgun", 't', Weapon_Railgun},
	{"Weapon_RocketLauncher", 't', Weapon_RocketLauncher},
	{"Weapon_RocketLauncher_Fire", 't', Weapon_RocketLauncher_Fire},
	{"Weapon_Shotgun", 't', Weapon_Shotgun},
	{"Weapon_SuperShotgun", 't', Weapon_SuperShotgun},
	{"actorMachineGun", 't', actorMachineGun},
	{"actor_attack", 't', actor_attack},
	{"actor_dead", 't', actor_dead},
	{"actor_die", 'd', actor_die},
	{"actor_fire", 't', actor_fire},
	{"actor_pain", 'p', actor_pain},
	{"actor_run", 't', actor_run},
	{"actor_stand", 't', actor_stand},
	{"actor_use", 'u', actor_use},
	{"actor_walk", 't', actor_walk},
	{"ai_run_melee", 't', ai_run_melee},
	{"ai_run_missile", 't', ai_run_missile},
	{"barrel_delay", 'd', barrel_delay},
	{"barrel_explode", 't', barrel_explode},
	{"barrel_touch", 'c', barrel_touch},
	{"berserk_attack_club", 't', berserk_attack_club},
	{"berserk_attack_spike", 't', berserk_attack_spike},
	{"berserk_dead", 't', berserk_dead},
	{"berserk_die", 'd', berserk_die},
	{"berserk_fidget", 't', berserk_fidget},
	{"berserk_melee", 't', berserk_melee},
	{"berserk_pain", 'p', berserk_pain},
	{"berserk_run", 't', berserk_run},
	{"berserk_search", 't', berserk_search},
	{"berserk_sight", 'o', berserk_sight},
	{"berserk_stand", 't', berserk_stand},
	{"berserk_strike", 't', berserk_strike},
	{"berserk_swing", 't', berserk_swing},
	{"berserk_walk", 't', berserk_walk},
	{"bfg_explode", 't', bfg_explode},
	{"bfg_think", 't', bfg_think},
	{"bfg_touch", 'c', bfg_touch},
	{"blaster_touch", 'c', blaster_touch},
	{"body_die", 'd', body_die},
	{"boss2_attack", 't', boss2_attack},
	{"boss2_attack_mg", 't', boss2_attack_mg},
	{"boss2_dead", 't', boss2_dead},
	{"boss2_die", 'd', boss2_die},
	{"boss2_firebullet_left", 't', boss2_firebullet_left},
	{"boss2_firebullet_right", 't', boss2_firebullet_right},
	{"boss2_pain", 'p', boss2_pain},
	{"boss2_reattack_mg", 't', boss2_reattack_mg},
	{"boss2_run", 't', boss2_run},
	{"boss2_search", 't', boss2_search},
	{"boss2_stand", 't', boss2_stand},
	{"boss2_walk", 't', boss2_walk},
	{"brain_chest_closed", 't', brain_chest_closed},
	{"brain_chest_open", 't', brain_chest_open},
	{"brain_dead", 't', brain_dead},
	{"brain_die", 'd', brain_die},
	{"brain_dodge", 'g', brain_dodge},
	{"brain_duck_down", 't', brain_duck_down},
	{"brain_duck_hold", 't', brain_duck_hold},
	{"brain_duck_up", 't', brain_duck_up},
	{"brain_hit_left", 't', brain_hit_left},
	{"brain_hit_right", 't', brain_hit_right},
	{"brain_idle", 't', brain_idle},
	{"brain_melee", 't', brain_melee},
	{"brain_pain", 'p', brain_pain},
	{"brain_run", 't', brain_run},
	{"brain_search", 't', brain_search},
	{"brain_sight", 'o', brain_sight},
	{"brain_stand", 't', brain_stand},
	{"brain_swing_left", 't', brain_swing_left},
	{"brain_swing_right", 't', brain_swing_right},
	{"brain_tentacle_attack", 't', brain_tentacle_attack},
	{"brain_walk", 't', brain_walk},
	{"button_done", 't', button_done},
	{"button_fire", 't', button_fire},
	{"button_killed", 'd', button_killed},
	{"button_return", 't', button_return},
	{"button_touch", 'c', button_touch},
	{"button_use", 'u', button_use},
	{"button_wait", 't', button_wait},
	{"chick_attack", 't', chick_attack},
	{"chick_attack1", 't', chick_attack1},
	{"chick_dead", 't', chick_dead},
	{"chick_die", 'd', chick_die},
	{"chick_dodge", 'g', chick_dodge},
	{"chick_duck_down", 't', chick_duck_down},
	{"chick_duck_hold", 't', chick_duck_hold},
	{"chick_duck_up", 't', chick_duck_up},
	{"chick_fidget", 't', chick_fidget},
	{"chick_melee", 't', chick_melee},
	{"chick_pain", 'p', chick_pain},
	{"chick_rerocket", 't', chick_rerocket},
	{"chick_reslash", 't', chick_reslash},
	{"chick_run", 't', chick_run},
	{"chick_sight", 'o', chick_sight},
	{"chick_slash", 't', chick_slash},
	{"chick_stand", 't', chick_stand},
	{"chick_walk", 't', chick_walk},
	{"commander_body_drop", 't', commander_body_drop},
	{"commander_body_think", 't', commander_body_think},
	{"commander_body_use", 'u', commander_body_use},
	{"debris_die", 'd', debris_die},
	{"door_blocked", 'o', door_blocked},
	{"door_go_down", 't', door_go_down},
	{"door_go_up", 'o', door_go_up},
	{"door_hit_bottom", 't', door_hit_bottom},
	{"door_hit_top", 't', door_hit_top},
	{"door_killed", 'd', door_killed},
	{"door_secret_blocked", 'o', door_secret_blocked},
	{"door_secret_die", 'd', door_secret_die},
	{"door_secret_done", 't', door_secret_done},
	{"door_secret_move1", 't', door_secret_move1},
	{"door_secret_move2", 't', door_secret_move2},
	{"door_secret_move3", 't', door_secret_move3},
	{"door_secret_move4", 't', door_secret_move4},
	{"door_secret_move5", 't', door_secret_move5},
	{"door_secret_move6", 't', door_secret_move6},
	{"door_secret_use", 'u', door_secret_use},
	{"door_touch", 'c', door_touch},
	{"door_use", 'u', door_use},
	{"drop_make_touchable", 't', drop_make_touchable},
	{"drop_temp_touch", 'c', drop_temp_touch},
	{"droptofloor", 't', droptofloor},
	{"flipper_bite", 't', flipper_bite},
	{"flipper_dead", 't', flipper_dead},
	{"flipper_die", 'd', flipper_die},
	{"flipper_melee", 't', flipper_melee},
	{"flipper_pain", 'p', flipper_pain},
	{"flipper_preattack", 't', flipper_preattack},
	{"flipper_run", 't', flipper_run},
	{"flipper_run_loop", 't', flipper_run_loop},
	{"flipper_sight", 'o', flipper_sight},
	{"flipper_stand", 't', flipper_stand},
	{"flipper_start_run", 't', flipper_start_run},
	{"flipper_walk", 't', flipper_walk},
	{"floater_attack", 't', floater_attack},
	{"floater_dead", 't', floater_dead},
	{"floater_die", 'd', floater_die},
	{"floater_fire_blaster", 't', floater_fire_blaster},
	{"floater_idle", 't', floater_idle},
	{"floater_melee", 't', floater_melee},
	{"floater_pain", 'p', floater_pain},
	{"floater_run", 't', floater_run},
	{"floater_sight", 'o', floater_sight},
	{"floater_stand", 't', floater_stand},
	{"floater_walk", 't', floater_walk},
	{"floater_wham", 't', floater_wham},
	{"floater_zap", 't', floater_zap},
	{"flyer_attack", 't', flyer_attack},
	{"flyer_check_melee", 't', flyer_check_melee},
	{"flyer_die", 'd', flyer_die},
	{"flyer_fireleft", 't', flyer_fireleft},
	{"flyer_fireright", 't', flyer_fireright},
	{"flyer_idle", 't', flyer_idle},
	{"flyer_loop_melee", 't', flyer_loop_melee},
	{"flyer_melee", 't', flyer_melee},
	{"flyer_nextmove", 't', flyer_nextmove},
	{"flyer_pain", 'p', flyer_pain},
	{"flyer_pop_blades", 't', flyer_pop_blades},
	{"flyer_run", 't', flyer_run},
	{"flyer_setstart", 't', flyer_setstart},
	{"flyer_sight", 'o', flyer_sight},
	{"flyer_slash_left", 't', flyer_slash_left},
	{"flyer_slash_right", 't', flyer_slash_right},
	{"flyer_stand", 't', flyer_stand},
	{"flyer_start", 't', flyer_start},
	{"flyer_stop", 't', flyer_stop},
	{"flyer_walk", 't', flyer_walk},
	{"flymonster_start", 't', flymonster_start},
	{"flymonster_start_go", 't', flymonster_start_go},
	{"func_clock_format_countdown", 't', func_clock_format_countdown},
	{"func_clock_reset", 't', func_clock_reset},
	{"func_clock_think", 't', func_clock_think},
	{"func_clock_use", 'u', func_clock_use},
	{"func_conveyor_use", 'u', func_conveyor_use},
	{"func_explosive_explode", 'd', func_explosive_explode},
	{"func_explosive_spawn", 'u', func_explosive_spawn},
	{"func_explosive_use", 'u', func_explosive_use},
	{"func_object_release", 't', func_object_release},
	{"func_object_touch", 'c', func_object_touch},
	{"func_object_use", 'u', func_object_use},
	{"func_timer_think", 't', func_timer_think},
	{"func_timer_use", 'u', func_timer_use},
	{"func_train_find", 't', func_train_find},
	{"func_wall_use", 'u', func_wall_use},
	{"gib_die", 'd', gib_die},
	{"gib_think", 't', gib_think},
	{"gib_touch", 'c', gib_touch},
	{"gladiator_attack", 't', gladiator_attack},
	{"gladiator_cleaver_swing", 't', gladiator_cleaver_swing},
	{"gladiator_dead", 't', gladiator_dead},
	{"gladiator_die", 'd', gladiator_die},
	{"gladiator_idle", 't', gladiator_idle},
	{"gladiator_melee", 't', gladiator_melee},
	{"gladiator_pain", 'p', gladiator_pain},
	{"gladiator_run", 't', gladiator_run},
	{"gladiator_search", 't', gladiator_search},
	{"gladiator_sight", 'o', gladiator_sight},
	{"gladiator_stand", 't', gladiator_stand},
	{"gladiator_walk", 't', gladiator_walk},
	{"gunner_attack", 't', gunner_attack},
	{"gunner_dead", 't', gunner_dead},
	{"gunner_die", 'd', gunner_die},
	{"gunner_dodge", 'g', gunner_dodge},
	{"gunner_duck_down", 't', gunner_duck_down},
	{"gunner_duck_hold", 't', gunner_duck_hold},
	{"gunner_duck_up", 't', gunner_duck_up},
	{"gunner_fidget", 't', gunner_fidget},
	{"gunner_fire_chain", 't', gunner_fire_chain},
	{"gunner_idlesound", 't', gunner_idlesound},
	{"gunner_opengun", 't', gunner_opengun},
	{"gunner_pain", 'p', gunner_pain},
	{"gunner_refire_chain", 't', gunner_refire_chain},
	{"gunner_run", 't', gunner_run},
	{"gunner_runandshoot", 't', gunner_runandshoot},
	{"gunner_search", 't', gunner_search},
	{"gunner_sight", 'o', gunner_sight},
	{"gunner_stand", 't', gunner_stand},
	{"gunner_walk", 't', gunner_walk},
	{"hover_attack", 't', hover_attack},
	{"hover_dead", 't', hover_dead},
	{"hover_deadthink", 't', hover_deadthink},
	{"hover_die", 'd', hover_die},
	{"hover_fire_blaster", 't', hover_fire_blaster},
	{"hover_pain", 'p', hover_pain},
	{"hover_reattack", 't', hover_reattack},
	{"hover_run", 't', hover_run},
	{"hover_search", 't', hover_search},
	{"hover_sight", 'o', hover_sight},
	{"hover_stand", 't', hover_stand},
	{"hover_start_attack", 't', hover_start_attack},
	{"hover_walk", 't', hover_walk},
	{"hurt_touch", 'c', hurt_touch},
	{"hurt_use", 'u', hurt_use},
	{"infantry_attack", 't', infantry_attack},
	{"infantry_cock_gun", 't', infantry_cock_gun},
	{"infantry_dead", 't', infantry_dead},
	{"infantry_die", 'd', infantry_die},
	{"infantry_dodge", 'g', infantry_dodge},
	{"infantry_duck_down", 't', infantry_duck_down},
	{"infantry_duck_hold", 't', infantry_duck_hold},
	{"infantry_duck_up", 't', infantry_duck_up},
	{"infantry_fidget", 't', infantry_fidget},
	{"infantry_fire", 't', infantry_fire},
	{"infantry_pain", 'p', infantry_pain},
	{"infantry_run", 't', infantry_run},
	{"infantry_sight", 'o', infantry_sight},
	{"infantry_smack", 't', infantry_smack},
	{"infantry_stand", 't', infantry_stand},
	{"infantry_swing", 't', infantry_swing},
	{"infantry_walk", 't', infantry_walk},
	{"insane_checkdown", 't', insane_checkdown},
	{"insane_checkup", 't', insane_checkup},
	{"insane_cross", 't', insane_cross},
	{"insane_dead", 't', insane_dead},
	{"insane_die", 'd', insane_die},
	{"insane_fist", 't', insane_fist},
	{"insane_moan", 't', insane_moan},
	{"insane_onground", 't', insane_onground},
	{"insane_pain", 'p', insane_pain},
	{"insane_run", 't', insane_run},
	{"insane_scream", 't', insane_scream},
	{"insane_shake", 't', insane_shake},
	{"insane_stand", 't', insane_stand},
	{"insane_walk", 't', insane_walk},
	{"jorgBFG", 't', jorgBFG},
	{"jorg_attack", 't', jorg_attack},
	{"jorg_attack1", 't', jorg_attack1},
	{"jorg_dead", 't', jorg_dead},
	{"jorg_death_hit", 't', jorg_death_hit},
	{"jorg_die", 'd', jorg_die},
	{"jorg_firebullet", 't', jorg_firebullet},
	{"jorg_firebullet_left", 't', jorg_firebullet_left},
	{"jorg_firebullet_right", 't', jorg_firebullet_right},
	{"jorg_idle", 't', jorg_idle},
	{"jorg_pain", 'p', jorg_pain},
	{"jorg_reattack1", 't', jorg_reattack1},
	{"jorg_run", 't', jorg_run},
	{"jorg_search", 't', jorg_search},
	{"jorg_stand", 't', jorg_stand},
	{"jorg_step_left", 't', jorg_step_left},
	{"jorg_step_right", 't', jorg_step_right},
	{"jorg_walk", 't', jorg_walk},
	{"light_use", 'u', light_use},
	{"makronBFG", 't', makronBFG},
	{"makron_attack", 't', makron_attack},
	{"makron_brainsplorch", 't', makron_brainsplorch},
	{"makron_dead", 't', makron_dead},
	{"makron_die", 'd', makron_die},
	{"makron_hit", 't', makron_hit},
	{"makron_pain", 'p', makron_pain},
	{"makron_popup", 't', makron_popup},
	{"makron_prerailgun", 't', makron_prerailgun},
	{"makron_run", 't', makron_run},
	{"makron_sight", 'o', makron_sight},
	{"makron_stand", 't', makron_stand},
	{"makron_step_left", 't', makron_step_left},
	{"makron_step_right", 't', makron_step_right},
	{"makron_taunt", 't', makron_taunt},
	{"makron_torso", 't', makron_torso},
	{"makron_torso_think", 't', makron_torso_think},
	{"makron_walk", 't', makron_walk},
	{"medic_attack", 't', medic_attack},
	{"medic_cable_attack", 't', medic_cable_attack},
	{"medic_checkattack", 'q', medic_checkattack},
	{"medic_continue", 't', medic_continue},
	{"medic_dead", 't', medic_dead},
	{"medic_die", 'd', medic_die},
	{"medic_dodge", 'g', medic_dodge},
	{"medic_duck_down", 't', medic_duck_down},
	{"medic_duck_hold", 't', medic_duck_hold},
	{"medic_duck_up", 't', medic_duck_up},
	{"medic_fire_blaster", 't', medic_fire_blaster},
	{"medic_hook_launch", 't', medic_hook_launch},
	{"medic_hook_retract", 't', medic_hook_retract},
	{"medic_idle", 't', medic_idle},
	{"medic_pain", 'p', medic_pain},
	{"medic_run", 't', medic_run},
	{"medic_search", 't', medic_search},
	{"medic_sight", 'o', medic_sight},
	{"medic_stand", 't', medic_stand},
	{"medic_walk", 't', medic_walk},
	{"misc_banner_think", 't', misc_banner_think},
	{"misc_blackhole_think", 't', misc_blackhole_think},
	{"misc_blackhole_use", 'u', misc_blackhole_use},
	{"misc_deadsoldier_die", 'd', misc_deadsoldier_die},
	{"misc_easterchick2_think", 't', misc_easterchick2_think},
	{"misc_easterchick_think", 't', misc_easterchick_think},
	{"misc_eastertank_think", 't', misc_eastertank_think},
	{"misc_satellite_dish_think", 't', misc_satellite_dish_think},
	{"misc_satellite_dish_use", 'u', misc_satellite_dish_use},
	{"misc_strogg_ship_use", 'u', misc_strogg_ship_use},
	{"misc_viper_bomb_prethink", 't', misc_viper_bomb_prethink},
	{"misc_viper_bomb_touch", 'c', misc_viper_bomb_touch},
	{"misc_viper_bomb_use", 'u', misc_viper_bomb_use},
	{"misc_viper_use", 'u', misc_viper_use},
	{"monster_death_use", 't', monster_death_use},
	{"monster_start", 'q', monster_start},
	{"monster_start_go", 't', monster_start_go},
	{"monster_think", 't', monster_think},
	{"monster_triggered_spawn", 't', monster_triggered_spawn},
	{"monster_triggered_spawn_use", 'u', monster_triggered_spawn_use},
	{"monster_triggered_start", 't', monster_triggered_start},
	{"monster_use", 'u', monster_use},
	{"multi_trigger", 't', multi_trigger},
	{"multi_wait", 't', multi_wait},
	{"mutant_check_jump", 'q', mutant_check_jump},
	{"mutant_check_landing", 't', mutant_check_landing},
	{"mutant_check_melee", 'q', mutant_check_melee},
	{"mutant_check_refire", 't', mutant_check_refire},
	{"mutant_checkattack", 'q', mutant_checkattack},
	{"mutant_dead", 't', mutant_dead},
	{"mutant_die", 'd', mutant_die},
	{"mutant_hit_left", 't', mutant_hit_left},
	{"mutant_hit_right", 't', mutant_hit_right},
	{"mutant_idle", 't', mutant_idle},
	{"mutant_idle_loop", 't', mutant_idle_loop},
	{"mutant_jump", 't', mutant_jump},
	{"mutant_jump_takeoff", 't', mutant_jump_takeoff},
	{"mutant_jump_touch", 'c', mutant_jump_touch},
	{"mutant_melee", 't', mutant_melee},
	{"mutant_pain", 'p', mutant_pain},
	{"mutant_run", 't', mutant_run},
	{"mutant_search", 't', mutant_search},
	{"mutant_sight", 'o', mutant_sight},
	{"mutant_stand", 't', mutant_stand},
	{"mutant_step", 't', mutant_step},
	{"mutant_swing", 't', mutant_swing},
	{"mutant_walk", 't', mutant_walk},
	{"mutant_walk_loop", 't', mutant_walk_loop},
	{"parasite_attack", 't', parasite_attack},
	{"parasite_dead", 't', parasite_dead},
	{"parasite_die", 'd', parasite_die},
	{"parasite_do_fidget", 't', parasite_do_fidget},
	{"parasite_drain_attack", 't', parasite_drain_attack},
	{"parasite_end_fidget", 't', parasite_end_fidget},
	{"parasite_idle", 't', parasite_idle},
	{"parasite_launch", 't', parasite_launch},
	{"parasite_pain", 'p', parasite_pain},
	{"parasite_reel_in", 't', parasite_reel_in},
	{"parasite_refidget", 't', parasite_refidget},
	{"parasite_run", 't', parasite_run},
	{"parasite_scratch", 't', parasite_scratch},
	{"parasite_search", 't', parasite_search},
	{"parasite_sight", 'o', parasite_sight},
	{"parasite_stand", 't', parasite_stand},
	{"parasite_start_run", 't', parasite_start_run},
	{"parasite_start_walk", 't', parasite_start_walk},
	{"parasite_tap", 't', parasite_tap},
	{"parasite_walk", 't', parasite_walk},
	{"path_corner_touch", 'c', path_corner_touch},
	{"plat_blocked", 'o', plat_blocked},
	{"plat_go_down", 't', plat_go_down},
	{"plat_go_up", 't', plat_go_up},
	{"plat_hit_bottom", 't', plat_hit_bottom},
	{"plat_hit_top", 't', plat_hit_top},
	{"plat_spawn_inside_trigger", 't', plat_spawn_inside_trigger},
	{"player_die", 'd', player_die},
	{"player_pain", 'p', player_pain},
	{"point_combat_touch", 'c', point_combat_touch},
	{"respawn", 't', respawn},
	{"rocket_touch", 'c', rocket_touch},
	{"rotating_blocked", 'o', rotating_blocked},
	{"rotating_touch", 'c', rotating_touch},
	{"rotating_use", 'u', rotating_use},
	{"soldier_attack", 't', soldier_attack},
	{"soldier_attack1_refire1", 't', soldier_attack1_refire1},
	{"soldier_attack1_refire2", 't', soldier_attack1_refire2},
	{"soldier_attack2_refire1", 't', soldier_attack2_refire1},
	{"soldier_attack2_refire2", 't', soldier_attack2_refire2},
	{"soldier_attack3_refire", 't', soldier_attack3_refire},
	{"soldier_attack6_refire", 't', soldier_attack6_refire},
	{"soldier_cock", 't', soldier_cock},
	{"soldier_dead", 't', soldier_dead},
	{"soldier_die", 'd', soldier_die},
	{"soldier_dodge", 'g', soldier_dodge},
	{"soldier_duck_down", 't', soldier_duck_down},
	{"soldier_duck_hold", 't', soldier_duck_hold},
	{"soldier_duck_up", 't', soldier_duck_up},
	{"soldier_fire1", 't', soldier_fire1},
	{"soldier_fire2", 't', soldier_fire2},
	{"soldier_fire3", 't', soldier_fire3},
	{"soldier_fire4", 't', soldier_fire4},
	{"soldier_fire6", 't', soldier_fire6},
	{"soldier_fire7", 't', soldier_fire7},
	{"soldier_fire8", 't', soldier_fire8},
	{"soldier_idle", 't', soldier_idle},
	{"soldier_pain", 'p', soldier_pain},
	{"soldier_run", 't', soldier_run},
	{"soldier_sight", 'o', soldier_sight},
	{"soldier_stand", 't', soldier_stand},
	{"soldier_walk", 't', soldier_walk},
	{"soldier_walk1_random", 't', soldier_walk1_random},
	{"spectator_respawn", 't', spectator_respawn},
	{"supertankMachineGun", 't', supertankMachineGun},
	{"supertankRocket", 't', supertankRocket},
	{"supertank_attack", 't', supertank_attack},
	{"supertank_dead", 't', supertank_dead},
	{"supertank_die", 'd', supertank_die},
	{"supertank_forward", 't', supertank_forward},
	{"supertank_pain", 'p', supertank_pain},
	{"supertank_reattack1", 't', supertank_reattack1},
	{"supertank_run", 't', supertank_run},
	{"supertank_search", 't', supertank_search},
	{"supertank_stand", 't', supertank_stand},
	{"supertank_walk", 't', supertank_walk},
	{"swimmonster_start", 't', swimmonster_start},
	{"swimmonster_start_go", 't', swimmonster_start_go},
	{"tank_attack", 't', tank_attack},
	{"tank_dead", 't', tank_dead},
	{"tank_die", 'd', tank_die},
	{"tank_doattack_rocket", 't', tank_doattack_rocket},
	{"tank_footstep", 't', tank_footstep},
	{"tank_idle", 't', tank_idle},
	{"tank_pain", 'p', tank_pain},
	{"tank_poststrike", 't', tank_poststrike},
	{"tank_reattack_blaster", 't', tank_reattack_blaster},
	{"tank_refire_rocket", 't', tank_refire_rocket},
	{"tank_run", 't', tank_run},
	{"tank_sight", 'o', tank_sight},
	{"tank_stand", 't', tank_stand},
	{"tank_thud", 't', tank_thud},
	{"tank_walk", 't', tank_walk},
	{"tank_windup", 't', tank_windup},
	{"target_actor_touch", 'c', target_actor_touch},
	{"target_crosslevel_target_think", 't', target_crosslevel_target_think},
	{"target_earthquake_think", 't', target_earthquake_think},
	{"target_earthquake_use", 'u', target_earthquake_use},
	{"target_explosion_explode", 't', target_explosion_explode},
	{"target_laser_off", 't', target_laser_off},
	{"target_laser_on", 't', target_laser_on},
	{"target_laser_start", 't', target_laser_start},
	{"target_laser_think", 't', target_laser_think},
	{"target_laser_use", 'u', target_laser_use},
	{"target_lightramp_think", 't', target_lightramp_think},
	{"target_lightramp_use", 'u', target_lightramp_use},
	{"target_string_use", 'u', target_string_use},
	{"teleporter_touch", 'c', teleporter_touch},
	{"train_blocked", 'o', train_blocked},
	{"train_next", 't', train_next},
	{"train_resume", 't', train_resume},
	{"train_use", 'u', train_use},
	{"train_wait", 't', train_wait},
	{"trigger_counter_use", 'u', trigger_counter_use},
	{"trigger_crosslevel_trigger_use", 'u', trigger_crosslevel_trigger_use},
	{"trigger_elevator_init", 't', trigger_elevator_init},
	{"trigger_elevator_use", 'u', trigger_elevator_use},
	{"trigger_enable", 'u', trigger_enable},
	{"trigger_gravity_touch", 'c', trigger_gravity_touch},
	{"trigger_key_use", 'u', trigger_key_use},
	{"trigger_monsterjump_touch", 'c', trigger_monsterjump_touch},
	{"trigger_push_touch", 'c', trigger_push_touch},
	{"trigger_relay_use", 'u', trigger_relay_use},
	{"turret_blocked", 'o', turret_blocked},
	{"turret_breach_finish_init", 't', turret_breach_finish_init},
	{"turret_breach_fire", 't', turret_breach_fire},
	{"turret_breach_think", 't', turret_breach_think},
	{"turret_driver_die", 'd', turret_driver_die},
	{"turret_driver_link", 't', turret_driver_link},
	{"turret_driver_think", 't', turret_driver_think},
	{"use_killbox", 'u', use_killbox},
	{"use_target_blaster", 'u', use_target_blaster},
	{"use_target_changelevel", 'u', use_target_changelevel},
	{"use_target_explosion", 'u', use_target_explosion},
	{"use_target_goal", 'u', use_target_goal},
	{"use_target_secret", 'u', use_target_secret},
	{"use_target_spawner", 'u', use_target_spawner},
	{"use_target_splash", 'u', use_target_splash},
	{"walkmonster_start", 't', walkmonster_start},
	{"walkmonster_start_go", 't', walkmonster_start_go},
	{"weapon_bfg_fire", 't', weapon_bfg_fire},
	{"weapon_grenadelauncher_fire", 't', weapon_grenadelauncher_fire},
	{"weapon_railgun_fire", 't', weapon_railgun_fire},
	{"weapon_shotgun_fire", 't', weapon_shotgun_fire},
	{"weapon_supershotgun_fire", 't', weapon_supershotgun_fire},
	{0, 0, 0}
};

const q2move_t q2moves[] = {
	{"actor_move_attack", &actor_move_attack},
	{"actor_move_death1", &actor_move_death1},
	{"actor_move_death2", &actor_move_death2},
	{"actor_move_flipoff", &actor_move_flipoff},
	{"actor_move_pain1", &actor_move_pain1},
	{"actor_move_pain2", &actor_move_pain2},
	{"actor_move_pain3", &actor_move_pain3},
	{"actor_move_run", &actor_move_run},
	{"actor_move_stand", &actor_move_stand},
	{"actor_move_taunt", &actor_move_taunt},
	{"actor_move_walk", &actor_move_walk},
	{"berserk_move_attack_club", &berserk_move_attack_club},
	{"berserk_move_attack_spike", &berserk_move_attack_spike},
	{"berserk_move_attack_strike", &berserk_move_attack_strike},
	{"berserk_move_death1", &berserk_move_death1},
	{"berserk_move_death2", &berserk_move_death2},
	{"berserk_move_pain1", &berserk_move_pain1},
	{"berserk_move_pain2", &berserk_move_pain2},
	{"berserk_move_run1", &berserk_move_run1},
	{"berserk_move_stand", &berserk_move_stand},
	{"berserk_move_stand_fidget", &berserk_move_stand_fidget},
	{"berserk_move_walk", &berserk_move_walk},
	{"boss2_move_attack_mg", &boss2_move_attack_mg},
	{"boss2_move_attack_post_mg", &boss2_move_attack_post_mg},
	{"boss2_move_attack_pre_mg", &boss2_move_attack_pre_mg},
	{"boss2_move_attack_rocket", &boss2_move_attack_rocket},
	{"boss2_move_death", &boss2_move_death},
	{"boss2_move_fidget", &boss2_move_fidget},
	{"boss2_move_pain_heavy", &boss2_move_pain_heavy},
	{"boss2_move_pain_light", &boss2_move_pain_light},
	{"boss2_move_run", &boss2_move_run},
	{"boss2_move_stand", &boss2_move_stand},
	{"boss2_move_walk", &boss2_move_walk},
	{"brain_move_attack1", &brain_move_attack1},
	{"brain_move_attack2", &brain_move_attack2},
	{"brain_move_death1", &brain_move_death1},
	{"brain_move_death2", &brain_move_death2},
	{"brain_move_defense", &brain_move_defense},
	{"brain_move_duck", &brain_move_duck},
	{"brain_move_idle", &brain_move_idle},
	{"brain_move_pain1", &brain_move_pain1},
	{"brain_move_pain2", &brain_move_pain2},
	{"brain_move_pain3", &brain_move_pain3},
	{"brain_move_run", &brain_move_run},
	{"brain_move_stand", &brain_move_stand},
	{"brain_move_walk1", &brain_move_walk1},
	{"chick_move_attack1", &chick_move_attack1},
	{"chick_move_death1", &chick_move_death1},
	{"chick_move_death2", &chick_move_death2},
	{"chick_move_duck", &chick_move_duck},
	{"chick_move_end_attack1", &chick_move_end_attack1},
	{"chick_move_end_slash", &chick_move_end_slash},
	{"chick_move_fidget", &chick_move_fidget},
	{"chick_move_pain1", &chick_move_pain1},
	{"chick_move_pain2", &chick_move_pain2},
	{"chick_move_pain3", &chick_move_pain3},
	{"chick_move_run", &chick_move_run},
	{"chick_move_slash", &chick_move_slash},
	{"chick_move_stand", &chick_move_stand},
	{"chick_move_start_attack1", &chick_move_start_attack1},
	{"chick_move_start_run", &chick_move_start_run},
	{"chick_move_start_slash", &chick_move_start_slash},
	{"chick_move_walk", &chick_move_walk},
	{"flipper_move_attack", &flipper_move_attack},
	{"flipper_move_death", &flipper_move_death},
	{"flipper_move_pain1", &flipper_move_pain1},
	{"flipper_move_pain2", &flipper_move_pain2},
	{"flipper_move_run_loop", &flipper_move_run_loop},
	{"flipper_move_run_start", &flipper_move_run_start},
	{"flipper_move_stand", &flipper_move_stand},
	{"flipper_move_start_run", &flipper_move_start_run},
	{"flipper_move_walk", &flipper_move_walk},
	{"floater_move_activate", &floater_move_activate},
	{"floater_move_attack1", &floater_move_attack1},
	{"floater_move_attack2", &floater_move_attack2},
	{"floater_move_attack3", &floater_move_attack3},
	{"floater_move_death", &floater_move_death},
	{"floater_move_pain1", &floater_move_pain1},
	{"floater_move_pain2", &floater_move_pain2},
	{"floater_move_pain3", &floater_move_pain3},
	{"floater_move_run", &floater_move_run},
	{"floater_move_stand1", &floater_move_stand1},
	{"floater_move_stand2", &floater_move_stand2},
	{"floater_move_walk", &floater_move_walk},
	{"flyer_move_attack2", &flyer_move_attack2},
	{"flyer_move_bankleft", &flyer_move_bankleft},
	{"flyer_move_bankright", &flyer_move_bankright},
	{"flyer_move_defense", &flyer_move_defense},
	{"flyer_move_end_melee", &flyer_move_end_melee},
	{"flyer_move_loop_melee", &flyer_move_loop_melee},
	{"flyer_move_pain1", &flyer_move_pain1},
	{"flyer_move_pain2", &flyer_move_pain2},
	{"flyer_move_pain3", &flyer_move_pain3},
	{"flyer_move_rollleft", &flyer_move_rollleft},
	{"flyer_move_rollright", &flyer_move_rollright},
	{"flyer_move_run", &flyer_move_run},
	{"flyer_move_stand", &flyer_move_stand},
	{"flyer_move_start", &flyer_move_start},
	{"flyer_move_start_melee", &flyer_move_start_melee},
	{"flyer_move_stop", &flyer_move_stop},
	{"flyer_move_walk", &flyer_move_walk},
	{"gladiator_move_attack_gun", &gladiator_move_attack_gun},
	{"gladiator_move_attack_melee", &gladiator_move_attack_melee},
	{"gladiator_move_death", &gladiator_move_death},
	{"gladiator_move_pain", &gladiator_move_pain},
	{"gladiator_move_pain_air", &gladiator_move_pain_air},
	{"gladiator_move_run", &gladiator_move_run},
	{"gladiator_move_stand", &gladiator_move_stand},
	{"gladiator_move_walk", &gladiator_move_walk},
	{"gunner_move_attack_chain", &gunner_move_attack_chain},
	{"gunner_move_attack_grenade", &gunner_move_attack_grenade},
	{"gunner_move_death", &gunner_move_death},
	{"gunner_move_duck", &gunner_move_duck},
	{"gunner_move_endfire_chain", &gunner_move_endfire_chain},
	{"gunner_move_fidget", &gunner_move_fidget},
	{"gunner_move_fire_chain", &gunner_move_fire_chain},
	{"gunner_move_pain1", &gunner_move_pain1},
	{"gunner_move_pain2", &gunner_move_pain2},
	{"gunner_move_pain3", &gunner_move_pain3},
	{"gunner_move_run", &gunner_move_run},
	{"gunner_move_runandshoot", &gunner_move_runandshoot},
	{"gunner_move_stand", &gunner_move_stand},
	{"gunner_move_walk", &gunner_move_walk},
	{"hover_move_attack1", &hover_move_attack1},
	{"hover_move_backward", &hover_move_backward},
	{"hover_move_death1", &hover_move_death1},
	{"hover_move_end_attack", &hover_move_end_attack},
	{"hover_move_forward", &hover_move_forward},
	{"hover_move_land", &hover_move_land},
	{"hover_move_pain1", &hover_move_pain1},
	{"hover_move_pain2", &hover_move_pain2},
	{"hover_move_pain3", &hover_move_pain3},
	{"hover_move_run", &hover_move_run},
	{"hover_move_stand", &hover_move_stand},
	{"hover_move_start_attack", &hover_move_start_attack},
	{"hover_move_stop1", &hover_move_stop1},
	{"hover_move_stop2", &hover_move_stop2},
	{"hover_move_takeoff", &hover_move_takeoff},
	{"hover_move_walk", &hover_move_walk},
	{"infantry_move_attack1", &infantry_move_attack1},
	{"infantry_move_attack2", &infantry_move_attack2},
	{"infantry_move_death1", &infantry_move_death1},
	{"infantry_move_death2", &infantry_move_death2},
	{"infantry_move_death3", &infantry_move_death3},
	{"infantry_move_duck", &infantry_move_duck},
	{"infantry_move_fidget", &infantry_move_fidget},
	{"infantry_move_pain1", &infantry_move_pain1},
	{"infantry_move_pain2", &infantry_move_pain2},
	{"infantry_move_run", &infantry_move_run},
	{"infantry_move_stand", &infantry_move_stand},
	{"infantry_move_walk", &infantry_move_walk},
	{"insane_move_crawl", &insane_move_crawl},
	{"insane_move_crawl_death", &insane_move_crawl_death},
	{"insane_move_crawl_pain", &insane_move_crawl_pain},
	{"insane_move_cross", &insane_move_cross},
	{"insane_move_down", &insane_move_down},
	{"insane_move_downtoup", &insane_move_downtoup},
	{"insane_move_jumpdown", &insane_move_jumpdown},
	{"insane_move_run_insane", &insane_move_run_insane},
	{"insane_move_run_normal", &insane_move_run_normal},
	{"insane_move_runcrawl", &insane_move_runcrawl},
	{"insane_move_stand_death", &insane_move_stand_death},
	{"insane_move_stand_insane", &insane_move_stand_insane},
	{"insane_move_stand_normal", &insane_move_stand_normal},
	{"insane_move_stand_pain", &insane_move_stand_pain},
	{"insane_move_struggle_cross", &insane_move_struggle_cross},
	{"insane_move_uptodown", &insane_move_uptodown},
	{"insane_move_walk_insane", &insane_move_walk_insane},
	{"insane_move_walk_normal", &insane_move_walk_normal},
	{"jorg_move_attack1", &jorg_move_attack1},
	{"jorg_move_attack2", &jorg_move_attack2},
	{"jorg_move_death", &jorg_move_death},
	{"jorg_move_end_attack1", &jorg_move_end_attack1},
	{"jorg_move_end_walk", &jorg_move_end_walk},
	{"jorg_move_pain1", &jorg_move_pain1},
	{"jorg_move_pain2", &jorg_move_pain2},
	{"jorg_move_pain3", &jorg_move_pain3},
	{"jorg_move_run", &jorg_move_run},
	{"jorg_move_stand", &jorg_move_stand},
	{"jorg_move_start_attack1", &jorg_move_start_attack1},
	{"jorg_move_start_walk", &jorg_move_start_walk},
	{"jorg_move_walk", &jorg_move_walk},
	{"makron_move_attack3", &makron_move_attack3},
	{"makron_move_attack4", &makron_move_attack4},
	{"makron_move_attack5", &makron_move_attack5},
	{"makron_move_death2", &makron_move_death2},
	{"makron_move_death3", &makron_move_death3},
	{"makron_move_pain4", &makron_move_pain4},
	{"makron_move_pain5", &makron_move_pain5},
	{"makron_move_pain6", &makron_move_pain6},
	{"makron_move_run", &makron_move_run},
	{"makron_move_sight", &makron_move_sight},
	{"makron_move_stand", &makron_move_stand},
	{"makron_move_walk", &makron_move_walk},
	{"medic_move_attackBlaster", &medic_move_attackBlaster},
	{"medic_move_attackCable", &medic_move_attackCable},
	{"medic_move_attackHyperBlaster", &medic_move_attackHyperBlaster},
	{"medic_move_death", &medic_move_death},
	{"medic_move_duck", &medic_move_duck},
	{"medic_move_pain1", &medic_move_pain1},
	{"medic_move_pain2", &medic_move_pain2},
	{"medic_move_run", &medic_move_run},
	{"medic_move_stand", &medic_move_stand},
	{"medic_move_walk", &medic_move_walk},
	{"mutant_move_attack", &mutant_move_attack},
	{"mutant_move_death1", &mutant_move_death1},
	{"mutant_move_death2", &mutant_move_death2},
	{"mutant_move_idle", &mutant_move_idle},
	{"mutant_move_jump", &mutant_move_jump},
	{"mutant_move_pain1", &mutant_move_pain1},
	{"mutant_move_pain2", &mutant_move_pain2},
	{"mutant_move_pain3", &mutant_move_pain3},
	{"mutant_move_run", &mutant_move_run},
	{"mutant_move_stand", &mutant_move_stand},
	{"mutant_move_start_walk", &mutant_move_start_walk},
	{"mutant_move_walk", &mutant_move_walk},
	{"parasite_move_break", &parasite_move_break},
	{"parasite_move_death", &parasite_move_death},
	{"parasite_move_drain", &parasite_move_drain},
	{"parasite_move_end_fidget", &parasite_move_end_fidget},
	{"parasite_move_fidget", &parasite_move_fidget},
	{"parasite_move_pain1", &parasite_move_pain1},
	{"parasite_move_run", &parasite_move_run},
	{"parasite_move_stand", &parasite_move_stand},
	{"parasite_move_start_fidget", &parasite_move_start_fidget},
	{"parasite_move_start_run", &parasite_move_start_run},
	{"parasite_move_start_walk", &parasite_move_start_walk},
	{"parasite_move_stop_run", &parasite_move_stop_run},
	{"parasite_move_stop_walk", &parasite_move_stop_walk},
	{"parasite_move_walk", &parasite_move_walk},
	{"soldier_move_attack1", &soldier_move_attack1},
	{"soldier_move_attack2", &soldier_move_attack2},
	{"soldier_move_attack3", &soldier_move_attack3},
	{"soldier_move_attack4", &soldier_move_attack4},
	{"soldier_move_attack6", &soldier_move_attack6},
	{"soldier_move_death1", &soldier_move_death1},
	{"soldier_move_death2", &soldier_move_death2},
	{"soldier_move_death3", &soldier_move_death3},
	{"soldier_move_death4", &soldier_move_death4},
	{"soldier_move_death5", &soldier_move_death5},
	{"soldier_move_death6", &soldier_move_death6},
	{"soldier_move_duck", &soldier_move_duck},
	{"soldier_move_pain1", &soldier_move_pain1},
	{"soldier_move_pain2", &soldier_move_pain2},
	{"soldier_move_pain3", &soldier_move_pain3},
	{"soldier_move_pain4", &soldier_move_pain4},
	{"soldier_move_run", &soldier_move_run},
	{"soldier_move_stand1", &soldier_move_stand1},
	{"soldier_move_stand3", &soldier_move_stand3},
	{"soldier_move_start_run", &soldier_move_start_run},
	{"soldier_move_walk1", &soldier_move_walk1},
	{"soldier_move_walk2", &soldier_move_walk2},
	{"supertank_move_attack1", &supertank_move_attack1},
	{"supertank_move_attack2", &supertank_move_attack2},
	{"supertank_move_attack3", &supertank_move_attack3},
	{"supertank_move_attack4", &supertank_move_attack4},
	{"supertank_move_backward", &supertank_move_backward},
	{"supertank_move_death", &supertank_move_death},
	{"supertank_move_end_attack1", &supertank_move_end_attack1},
	{"supertank_move_forward", &supertank_move_forward},
	{"supertank_move_pain1", &supertank_move_pain1},
	{"supertank_move_pain2", &supertank_move_pain2},
	{"supertank_move_pain3", &supertank_move_pain3},
	{"supertank_move_run", &supertank_move_run},
	{"supertank_move_stand", &supertank_move_stand},
	{"supertank_move_turn_left", &supertank_move_turn_left},
	{"supertank_move_turn_right", &supertank_move_turn_right},
	{"tank_move_attack_blast", &tank_move_attack_blast},
	{"tank_move_attack_chain", &tank_move_attack_chain},
	{"tank_move_attack_fire_rocket", &tank_move_attack_fire_rocket},
	{"tank_move_attack_post_blast", &tank_move_attack_post_blast},
	{"tank_move_attack_post_rocket", &tank_move_attack_post_rocket},
	{"tank_move_attack_pre_rocket", &tank_move_attack_pre_rocket},
	{"tank_move_attack_strike", &tank_move_attack_strike},
	{"tank_move_death", &tank_move_death},
	{"tank_move_pain1", &tank_move_pain1},
	{"tank_move_pain2", &tank_move_pain2},
	{"tank_move_pain3", &tank_move_pain3},
	{"tank_move_reattack_blast", &tank_move_reattack_blast},
	{"tank_move_run", &tank_move_run},
	{"tank_move_stand", &tank_move_stand},
	{"tank_move_start_run", &tank_move_start_run},
	{"tank_move_start_walk", &tank_move_start_walk},
	{"tank_move_stop_run", &tank_move_stop_run},
	{"tank_move_stop_walk", &tank_move_stop_walk},
	{"tank_move_walk", &tank_move_walk},
	{0, 0}
};

# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.
#
# review-ragdoll.ps1 -- run the ragdoll review (cl_ragreview) in a game of its own
#
#   .\review-ragdoll.ps1 -Menu                      pick where to start
#   .\review-ragdoll.ps1                            the full cycle with the player
#   .\review-ragdoll.ps1 -Scene surfaces -Subject soldier
#   .\review-ragdoll.ps1 -Scene gibliquids -Subject ogre
#
# The game is build\win\glquake.exe beside this script, run on the Quake
# data in -BaseDir (the current folder if not given).  Tab goes on to the
# next group of scenes as it runs (Shift+Tab back), so any start reaches them
# all.  Escape ends the review and the game with it.  Everything the review is asked for is checked by the
# command itself, which says what's wrong in the console.

param(
	[string]$Exe = (Join-Path $PSScriptRoot 'build\win\glquake.exe'),
	[string]$BaseDir = (Get-Location).Path,
	[ValidateSet('player','soldier','dog','enforcer','ogre','knight','death-knight','scrag','zombie','fiend','shambler','vore','rotfish')]
	[string]$Subject = 'player',
	[ValidateSet('id1', 'rogue', 'hipnotic')]
	[string]$Game,
	# Fly the review instead of watching each scene from its seat.
	[switch]$FreeCamera,
	# Kill with an inflictor that is removed on impact, as a rocket is.
	[switch]$RemoveInflictor,
	# Strike one piece of flat ground from a different side each scene.
	[switch]$Hits,
	# Pick a group of scenes before the game starts.
	[switch]$Menu,
	# The map to review on.  The stairs, underwater and lift scenes name DM3's
	# own places; the hits and the liquid scenes run on any map with the
	# liquid they ask for, and take its widest pool.  Left out, a liquid scene
	# goes to a map with a lot of that liquid.
	[string]$Map,
	# A single scene instead of the cycle.  The surface scenes watch the
	# liquid itself from just over it, the pool's edge in the picture; -Gib
	# drops loose parts instead of a whole body, -Corpse blows a settled body
	# apart in the pool.
	[ValidateSet('all','hits','surfaces','gibliquids','reactions','range','knockdown','stairs','stairsback','gibstairs','wall','gibwall','airblast','drop','corpseblast','water','lift','slime','lava',
		'surfacewater','surfaceslime','surfacelava',
		'hitfront','hitside','hitground','hitabove','hitdiagonal','reactfront','reactback','reactleft','reactright')]
	[string]$Scene,
	# The pain sequence the live hits hold their subject to.
	[ValidateSet('pain1','painb','painc')]
	[string]$PainSequence = 'pain1',
	[ValidateSet('4','12','24')]
	[int]$Damage = 12,
	# The range's target's health, to start and after a reset.
	[ValidateRange(1, 999)]
	[int]$Health = 100,
	# Go into the full cycle at this scene, with repeat and next as ever.
	[ValidateSet('knockdown','stairs','stairsback','wall','gibwall','airblast','drop','corpseblast','water','lift',
		'surfacewater','surfaceslime','surfacelava')]
	[string]$StartScene,
	# Every death past QuakeC's gib threshold.
	[switch]$Gib,
	# Watch the liquid scenes from low over the surface, not down onto it:
	# the low seat shows a hollow's profile and the pool's edge, the high one
	# the body lying in the liquid.
	[switch]$LowView,
	# Once the body has settled, shoot it, blow it apart, then shoot the
	# loose parts.
	[switch]$Corpse,
	[ValidateRange(5.0, 30.0)]
	[double]$SecondsPerScene = 5.0,
	# Every staged player holds this instead of the scene's own weapon.
	[ValidateSet('shotgun', 'supershotgun', 'nailgun', 'supernailgun', 'grenade', 'rocket', 'lightning', 'axe', 'hammer')]
	[string]$Weapon,
	# How hard a blast pushes a whole corpse (cl_corpseblastpush) for the run.
	[ValidateRange(0.0, 2.0)]
	[double]$BlastPushScale
)

$ErrorActionPreference = 'Stop'
if ($Menu) {
	if ($Scene -or $Hits -or $StartScene) {
		throw 'Use -Menu to pick the review, or name one with -Scene, -Hits or -StartScene.'
	}
	Write-Host 'Ragdoll review'
	Write-Host '1. Full cycle with liquid drops'
	Write-Host '2. Blast directions'
	Write-Host '3. Liquid surfaces'
	Write-Host '4. Gibbed liquid drops'
	Write-Host '5. Live directional hit reactions'
	Write-Host '6. Start at the airborne blast'
	Write-Host '7. Interactive weapon range'
	do {
		$choice = (Read-Host 'Choose 1-7, Enter for 1, or Q to quit').Trim()
	} until ($choice -match '^[1-7qQ]?$')
	if ($choice -eq 'q') { exit 0 }
	$Scene = switch ($choice) {
		'2' { 'hits' }
		'3' { 'surfaces' }
		'4' { 'gibliquids' }
		'5' { 'reactions' }
		'7' { 'range' }
		default { 'all' }
	}
	if ($choice -eq '6') { $StartScene = 'airblast' }
}
$selected = if ($Scene) { $Scene } elseif ($Hits) { 'hits' } else { 'all' }
$liquidCycle = $selected -in @('surfaces', 'gibliquids')
$reactions = $selected -in @('reactions','reactfront','reactback','reactleft','reactright')
if ($Weapon -eq 'hammer') {
	# Mjolnir is the first mission pack's
	if ($Game -and $Game -ne 'hipnotic') { throw '-Weapon hammer needs -Game hipnotic.' }
	$Game = 'hipnotic'
}
if (-not (Test-Path -LiteralPath $Exe -PathType Leaf)) {
	Write-Error "No game at '$Exe': build it with make-win, or give -Exe."
	exit 1
}

$review = @('+cl_ragreview', $selected, 'subject', $Subject)
if ($StartScene) { $review += @('start', $StartScene) }
if ($FreeCamera) { $review += 'free' }
if ($PSBoundParameters.ContainsKey('SecondsPerScene')) {
	$review += @('seconds', $SecondsPerScene.ToString([Globalization.CultureInfo]::InvariantCulture))
}
if ($Gib) { $review += 'gib' }
if ($LowView) { $review += 'lowview' }
if ($Corpse) { $review += 'corpse' }
if ($Weapon) { $review += @('weapon', $Weapon) }
if ($PSBoundParameters.ContainsKey('PainSequence')) { $review += @('pain', $PainSequence) }
if ($PSBoundParameters.ContainsKey('Damage')) { $review += @('damage', $Damage) }
if ($PSBoundParameters.ContainsKey('Health')) { $review += @('health', $Health) }
if ($PSBoundParameters.ContainsKey('BlastPushScale')) { $review += @('push', $BlastPushScale.ToString([Globalization.CultureInfo]::InvariantCulture)) }
if ($RemoveInflictor) { $review += 'removeinflictor' }
if ($Map) { $review += @('map', $Map) }
$review += 'quit'

Write-Host "Ragdoll subject: $Subject"
if ($Subject -eq 'zombie' -and $selected -eq 'all') {
	Write-Host 'The Zombie cycle opens with a knockdown it gets up from; the rest of the cycle kills it for good.'
}
if ($Subject -eq 'rotfish' -and $selected -eq 'all' -and -not $StartScene) {
	Write-Host 'The Rotfish cycle opens with a death under water.'
}
switch ($selected) {
	'hits' { Write-Host 'The same flat ground struck from the front, the side, the ground at the feet, above and a low diagonal, in turn.' }
	'all' {
		Write-Host 'The DM3 scenes, then the water, slime and lava drops: to E3M1 for slime and E3M6 for lava, then back to DM3.'
		if ($StartScene) { Write-Host "Starting at $StartScene." }
	}
	'reactions' { Write-Host 'The same living subject shot from the front, back, left and right, and not killed.' }
	'range' { Write-Host "Fly and shoot a $Subject target starting at $Health HP." }
	'corpseblast' { Write-Host "Three $Subject corpses and one rocket." }
	default {
		if ($liquidCycle) {
			$drop = if ($selected -eq 'gibliquids' -or $Gib) { 'gibbed pieces' } else { 'the whole body' }
			Write-Host "The review drops $drop into water in DM3, slime in E3M1 and lava in E3M6, then again."
		} else { Write-Host "The $selected scene." }
	}
}
if ($Weapon) { Write-Host "Every staged player holds the $Weapon." }
if ($reactions) { Write-Host "Pain sequence $PainSequence, $Damage damage a hit." }
if ($selected -like 'surface*') {
	Write-Host 'Surface review: the camera sits low behind the pool''s edge and looks back across the liquid, so the hollow'
	Write-Host 'the body presses into the surface, the way the edge takes it, and how long each liquid holds it are all in'
	Write-Host 'one picture.  Water gives way least and springs back soonest, slime holds a dent, and lava barely moves.'
}
if ($selected -eq 'range') {
	Write-Host 'WASD flies, E rises, Q descends.  The mouse aims, the left button fires, 1-8 choose the weapon.'
	Write-Host '[ and ] change the health by 10 and set it.  G sets the living target to 1 HP.  R or Enter resets it.  The wheel changes subject.  Escape ends it.'
} elseif ($selected -eq 'knockdown') {
	Write-Host 'The left button or Enter repeats.  P pauses or goes on.  F switches between the scene''s camera and flying.  Escape ends it.'
} else {
	Write-Host 'The left button or Enter repeats.  The wheel changes subject.  P pauses or goes on.  F switches between the scene''s camera and flying.  Escape ends it.'
}
if ($selected -in @('all', 'hits', 'surfaces', 'gibliquids', 'reactions')) {
	Write-Host 'The right button or Space goes on to the next.  M lists the scenes, each on its key.'
}
Write-Host 'Tab goes on to the next group of scenes, Shift+Tab back: all, hits, surfaces, gibliquids, reactions (the range is only by asking for it).'
if ($selected -eq 'knockdown') {
	Write-Host 'A hit that doesn''t kill knocks the Zombie down: watch it get back up.'
} elseif ($Gib) {
	if ($Subject -eq 'rotfish') { Write-Host 'The Rotfish dies whole; a blast after takes it apart.' }
	else { Write-Host 'Every death goes past the gib threshold, and the body comes apart.' }
}
if ($Corpse) {
	Write-Host 'Corpse damage: once the body settles it''s shot twice from either side, again from the front, then a rocket'
	Write-Host 'beside it takes it apart and another goes into the loose parts, all through id''s own FireBullets and'
	Write-Host 'T_MissileTouch.  The kill is shallow, so the body has all its damage after death to spend before the blast.'
}
if ($FreeCamera) { Write-Host 'The camera starts flying: WASD and the mouse, Q and E down and up.' }
if ($RemoveInflictor) { Write-Host 'The inflictor is removed on impact, as a rocket removes itself.' }

$gameArgs = @('-basedir', $BaseDir)
if ($Game -and $Game -ne 'id1') { $gameArgs += @('-game', $Game) }
& $Exe @gameArgs @review

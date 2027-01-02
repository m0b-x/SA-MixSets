#pragma once

/*
	Effects which the game advances once per frame, so they change with the FPS.

	Drunk effect, G_DrunkEffectFPS: looks and feels as if the game would run at this FPS.
	  - The camera sways 5 degrees of its circle per frame.
	  - The steering of a drunk driver is delayed by up to 9 frames.
	  How drunk the player is doesn't change. In SA-MP the client counts that down once per frame,
	  and servers read it to know the FPS of the player, so it has to stay like that.

	Thunder, G_ThunderFrequency: multiplier for how often lightning strikes, the same at any FPS.
	  The game rolls for it once per frame: every 5.5 seconds on average at 30 FPS.
	  Soundize sets its own chance for it every frame. In interiors, where the game has no lightning, it also
	  pretends that one struck if there was none for 25 seconds, only to play its thunder.
	  With G_OverrideSoundizeThunder the multiplier replaces the first and applies to the second.

	Lightning flash, G_LightningFlashLength: multiplier for how long it lasts, the same at any FPS.
	  The game rolls for its end once per frame: after 0.36 seconds on average at 30 FPS. It also rolls
	  for the flicker, and counts the frames to know how close the lightning was: longer = louder and
	  sooner thunder. That is kept like at 30 FPS too, whatever the multiplier is.
	With G_NoLightningFlash the sky doesn't become white and the world doesn't become bright. The thunder stays as it is.

	All are read when they are used, so they can change at any time. Negative = like the original game.
*/
class FrameEffects {
public:
	// Installs what the current settings need, can be called again
	static void Setup();

	// Once per frame, after CWeather::Update and before the scripts
	static void OnFrame();
};

/*
 * Copyright © 2009-2020 Frictional Games
 *
 * This file is part of Amnesia: The Dark Descent.
 *
 * Amnesia: The Dark Descent is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.

 * Amnesia: The Dark Descent is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with Amnesia: The Dark Descent.  If not, see <https://www.gnu.org/licenses/>.
 */

#ifndef HPL_LIGHT_STATE_H
#define HPL_LIGHT_STATE_H

#include "graphics/Color.h"

namespace hpl {

	//------------------------------------------

	// A light's authored tuning. There is one lighting model: every renderer
	// tier shades a light from this same intensity, reach and colour. Fades,
	// flicker and scripts never write these -- they move the level on
	// cLightState, and the intensity is what that level animates.
	class cLightTuningState
	{
	public:
		float mfIntensity = 1.0f;
		// Where attenuation ends.
		float mfReach = 1.0f;
		float mfSourceRadius = 0.0f;
		// No reach was authored, so it follows the intensity and colour and
		// keeps following them as scripts change them.
		bool mbReachFollowsIntensity = false;

		// Endpoints of the animated intensity at level 1 and level 0.
		float mfOnValue = 1.0f;
		float mfOffValue = 0.0f;

		cColor mDiffuseColor = cColor(1);
		cColor mDefaultDiffuseColor = cColor(1);
		bool mbCastShadows = false;
	};

	//------------------------------------------

	// The colour drive: a scale over the authored colour. Snapshotted whole by
	// the flicker, which has to remember the colour it returns to.
	class cLightColorDrive
	{
	public:
		cColor mColorScale = cColor(1);
		// A script faded a channel the tuning authored at zero, so there is no
		// ratio to scale: this colour applies outright until the next ratio
		// write clears it.
		bool mbColorAbsolute = false;
		cColor mAbsoluteColor = cColor(1);
	};

	//------------------------------------------

	// A light's authored tuning plus the drive that animates it.
	class cLightState
	{
	public:
		cLightTuningState mTuning;

		// 1 = the authored ON intensity, 0 = the authored flicker OFF intensity.
		float mfLevel = 1.0f;

		cLightColorDrive mColorDrive;
	};

	//------------------------------------------

};
#endif // HPL_LIGHT_STATE_H

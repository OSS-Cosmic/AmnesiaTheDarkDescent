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

#ifndef HPL_RESOURCES_TYPES_H
#define HPL_RESOURCES_TYPES_H

#include <stdio.h>

#include "system/SystemTypes.h"

namespace tinyxml2 {
	class XMLDocument;
	class XMLElement;
}

namespace hpl {

	/** Priority for resource directories without an explicit override. */
	const int klFileSearchDefaultPriority = 0;
	/** Priority for a selected custom story, so it can override shipped files. */
	const int klFileSearchCustomStoryPriority = 1;

	//change to own file type?
	typedef FILE tFile;
	
	//-------------------------------------------------------

	typedef tFlag tWorldLoadFlag;

	#define eWorldLoadFlag_NoLights					(0x00000001)
	#define eWorldLoadFlag_NoEntities				(0x00000002)
	#define eWorldLoadFlag_NoGameEntities			(0x00000004)
	#define eWorldLoadFlag_NoDynamicGameEntities	(0x00000008)
	#define eWorldLoadFlag_FastPhysicsLoad			(0x00000010)
	#define eWorldLoadFlag_FastStaticLoad			(0x00000020)
	#define eWorldLoadFlag_FastEntityLoad			(0x00000040)

	typedef tFlag tMeshLoadFlag;

	#define eMeshLoadFlag_NoGeometry		(0x00000001)
	#define eMeshLoadFlag_NoMaterial		(0x00000002)

	//-------------------------------------------------------

	typedef tFlag tBitmapLoadFlag;

	#define eBitmapLoadFlag_ForceNoCompression		(0x00000001)

	typedef tFlag tBitmapSaveFlag;

	//-------------------------------------------------------
	class cBinaryBuffer;

	typedef std::vector<tinyxml2::XMLDocument*> tXmlDocumentList;
	typedef tXmlDocumentList::iterator tXmlDocumentListIt;

	typedef std::vector<cBinaryBuffer*> tBinaryBufferList;
	typedef tBinaryBufferList::iterator tBinaryBufferListIt;

	//-------------------------------------------------------

	// Billboard with a ConnectLight attribute, resolved once all of a file's
	// objects exist. The light tints the billboard by its diffuse colour.
	class cEFL_LightBillboardConnection
	{
	public:
		int msBillboardID;
		tString msLightName;
	};

	typedef std::vector<cEFL_LightBillboardConnection> tEFL_LightBillboardConnectionList;
	typedef tEFL_LightBillboardConnectionList::iterator tEFL_LightBillboardConnectionListIt;
	
	//-------------------------------------------------------

};
#endif // HPL_RESOURCES_TYPES_H

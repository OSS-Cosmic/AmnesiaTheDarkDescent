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

#ifndef HPL_SCENE_TYPES_H
#define HPL_SCENE_TYPES_H

#include <vector>
#include <vector>

namespace hpl 
{

	//-----------------------------------------

	enum eWorldContainerType
	{
		eWorldContainerType_Static,
		eWorldContainerType_Dynamic,
		eWorldContainerType_LastEnum,
	};

	//-----------------------------------------

	enum eLightBoxBlendFunc
	{
		eLightBoxBlendFunc_Replace,
		eLightBoxBlendFunc_Add,
		eLightBoxBlendFunc_LastEnum
	};

	//-----------------------------------------

	typedef tFlag tObjectVariabilityFlag;

	#define eObjectVariabilityFlag_Static	(0x00000001)
	#define eObjectVariabilityFlag_Dynamic	(0x00000002)

	#define eObjectVariabilityFlag_All		(eObjectVariabilityFlag_Static | eObjectVariabilityFlag_Dynamic)


	typedef tFlag tWorldDestroyAllFlag;

	#define eWorldDestroyAllFlag_SkipStaticEntities	(0x00000001)
	#define eWorldDestroyAllFlag_SkipPhysics		(0x00000002)


    //-----------------------------------------

	enum eRendererMessage
	{
		eRendererMessage_PostSolid,
		eRendererMessage_PostTranslucent,
		eRendererMessage_PostGBuffer,
		eRendererMessage_LastEnum
	};

	//-----------------------------------------

	enum eBillboardType
	{
		eBillboardType_Point,
		eBillboardType_Axis,
		eBillboardType_FixedAxis,
		eBillboardType_LastEnum
	};
	
    //-----------------------------------------
	
	class iEntity3D;

	class iEntityCallback
	{
	public:
		virtual void OnTransformUpdate(iEntity3D * apEntity)=0;
	};

	typedef std::vector<iEntityCallback*> tEntityCallbackList;
	typedef tEntityCallbackList::iterator tEntityCallbackListIt;

	//------------------------------------------

	class cRendererCallbackFunctions;

	class iRendererCallback
	{
	public:
		virtual void OnPostSolidDraw(cRendererCallbackFunctions *apFunctions)=0;
		virtual void OnPostTranslucentDraw(cRendererCallbackFunctions *apFunctions)=0;
		virtual void OnPostPostGBufferDraw(cRendererCallbackFunctions *apFunctions){}

		void RunMessage(eRendererMessage aMessage, cRendererCallbackFunctions *apFunctions)
		{
			switch(aMessage)
			{
			case eRendererMessage_PostSolid:
				OnPostSolidDraw(apFunctions); break;
			case eRendererMessage_PostTranslucent:
				OnPostTranslucentDraw(apFunctions); break;
			case eRendererMessage_PostGBuffer:
				OnPostPostGBufferDraw(apFunctions); break;
			}
		}
	};

	//------------------------------------------

	typedef std::vector<iRendererCallback*> tRendererCallbackList;
	typedef tRendererCallbackList::iterator tRendererCallbackListIt;

    //------------------------------------------
	
	class iRenderableContainerNode;

	typedef std::vector<iRenderableContainerNode*> tRenderableContainerNodeList;
	typedef tRenderableContainerNodeList::iterator tRenderableContainerNodeListIt;

	//------------------------------------------
	
	class iEntity3D;

	typedef std::vector<iEntity3D*> tEntity3DList;
	typedef tEntity3DList::iterator tEntity3DListIt;


	//------------------------------------------

	class cNode3D;

	typedef std::vector<cNode3D*> tNode3DList;
	typedef tNode3DList::iterator tNode3DListIt;


	
	//------------------------------------------

	class iLight;
	class cMeshEntity;
	class cSubMeshEntity;
	class cBillboard;
	class cBeam;
	class cParticleSystem;
    class cSoundEntity;
	class cGuiSetEntity;
	class cAINodeContainer;
	class cAStarHandler;
	class cRopeEntity;
	class cFogArea;
	class cAnimationState;
	class cDummyRenderable;

	//------------------------------------------
	
	typedef std::vector<iLight*> tLightList;
	typedef std::vector<iLight*>::iterator tLightListIt;

	typedef std::vector<cMeshEntity*> tMeshEntityList;
	typedef std::vector<cMeshEntity*>::iterator tMeshEntityListIt;

	typedef std::vector<cBillboard*> tBillboardList;
	typedef std::vector<cBillboard*>::iterator tBillboardListIt;

	typedef std::vector<cBeam*> tBeamList;
	typedef std::vector<cBeam*>::iterator tBeamListIt;

	typedef std::vector<cParticleSystem*> tParticleSystemList;
	typedef tParticleSystemList::iterator tParticleSystemListIt;

	typedef std::vector<cSoundEntity*> tSoundEntityList;
	typedef std::vector<cSoundEntity*>::iterator tSoundEntityListIt;

	typedef std::vector<cGuiSetEntity*> tGuiSetEntityList;
	typedef std::vector<cGuiSetEntity*>::iterator tGuiSetEntityListIt;

	typedef std::vector<cRopeEntity*> tRopeEntityList;
	typedef std::vector<cRopeEntity*>::iterator tRopeEntityListIt;

	typedef std::vector<cFogArea*> tFogAreaList;
	typedef std::vector<cFogArea*>::iterator tFogAreaListIt;

	typedef std::vector<cDummyRenderable*> tDummyRenderableList;
	typedef tDummyRenderableList::iterator tDummyRenderableListIt;

	typedef std::vector<cAINodeContainer*> tAINodeContainerList;
	typedef std::vector<cAINodeContainer*>::iterator tAINodeContainerListIt;

	typedef std::vector<cAStarHandler*> tAStarHandlerList;
	typedef std::vector<cAStarHandler*>::iterator tAStarHandlerIt;

	typedef std::vector<cAnimationState*> tAnimationStateVec;
	typedef tAnimationStateVec::iterator tAnimationStateVecIt;

	typedef std::map<tString, int> tAnimationStateIndexMap;
	typedef tAnimationStateIndexMap::iterator tAnimationStateIndexMapIt;

	//-------------------------------------------------------------------


	//------------------------------------------

	class iLight;
	
	typedef std::set<iLight*> tLightSet;
	typedef tLightSet::iterator tLightSetIt;

	typedef std::vector<iLight*> tLightVec;
	typedef tLightVec::iterator tLightVecIt;


	//------------------------------------------


}

#endif // HPL_SCENE_TYPES_H

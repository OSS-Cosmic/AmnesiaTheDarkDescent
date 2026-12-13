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

#include "scene/Light.h"
#include "scene/LightParameters.h"

#include "system/String.h"

#include "resources/XmlHelper.h"
#include <tinyxml2.h>


#include "system/LowLevelSystem.h"
#include "system/Platform.h"

#include "math/Math.h"

#include "graphics/Color.h"   // sRGBToLinear

//The light-model constants the reach derivation is defined against, shared with
//the shaders rather than mirrored (amnesia/slang is on the include path).
#include "Constants.h"        // kLightRadianceFloor, kPointLightSourceRadiusSq

#include "resources/Resources.h"
#include "resources/TextureManager.h"
#include "resources/FileSearcher.h"
#include "graphics/Image.h"

#include "scene/ParticleSystem.h"
#include "scene/World.h"
#include "scene/BillBoard.h"
#include "scene/SoundEntity.h"
#include "scene/MeshEntity.h"
#include "scene/Camera.h"

#include "graphics/Material.h"
#include "graphics/MaterialType.h"
#include "graphics/SubMesh.h"
#include "graphics/Renderer.h"



namespace hpl {

	//////////////////////////////////////////////////////////////////////////
	// HELPERS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	float DeriveLightIntensityForReach(float afReach, const cColor &aLitDiffuseColor)
	{
		return DeriveLightIntensityForReach(afReach, aLitDiffuseColor.r, aLitDiffuseColor.g,
		                                    aLitDiffuseColor.b);
	}

	//////////////////////////////////////////////////////////////////////////
	// CONSTRUCTORS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	iLight::iLight(tString asName, cResources *apResources) : iRenderable(asName)
	{
		///////////////////////////////
		//Managers and highlevel init
		mpWorld = NULL;
		mpTextureManager = apResources->GetTextureManager();
		mpFileSearcher = apResources->GetFileSearcher();

		///////////////////////////////
		//Render properties
		mbApplyTransformToBV = false;

		mfShadowMapBlurAmount = 6.0f;
		mbOcclusionCullShadowCasters = false;
			
		///////////////////////////////
		//Fade and flicker init
		mSpecularColor = 0;
		mlShadowCastersAffected = eObjectVariabilityFlag_All;
		// The tuning starts dark; the loader or the creating code fills it in.
		mState = cLightState();
		{
			cLightTuningState& tuning = mState.mTuning;
			tuning.mfIntensity = 0;
			tuning.mfReach = 0;
			tuning.mfSourceRadius = 0;
			tuning.mfOnValue = 0;
			tuning.mfOffValue = 0;
			tuning.mDiffuseColor = 0;
			tuning.mDefaultDiffuseColor = 0;
			tuning.mbCastShadows = false;
		}
		InvalidateResolved();
		mfFadeTime=0;
		mbFlickering = false;
	
		mfFlickerStateLength = 0;
		mfFlickerOnLevel = 1.0f;

		mfFadeTime =0;
		mfFadeDuration =0;

		mfBrightness = 1.0f;
		mfFalloff = 1.0f;

		///////////////////////////////
		//Data init
		// Forward+ uses a clamp-to-edge static sampler at the falloff binding.
		SetFalloffMap(mpTextureManager->Create1DImage("core_falloff_linear", false).Release());
	}

	//-----------------------------------------------------------------------

	iLight::~iLight()
	{
		// m_falloffMap / m_goboImage (SharedResourceHandle) free themselves.
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PUBLIC METHODS
	//////////////////////////////////////////////////////////////////////////
	
	//-----------------------------------------------------------------------

	void iLight::OnChangeVisible()
	{ 
		for(size_t i =0; i<mvBillboards.size(); ++i)
		{
			mvBillboards[i].mpBillboard->SetVisible(mbIsVisible);
		}
	}

	bool iLight::IsVisible()
	{ 
		const cColor& diffuse = GetDiffuseColor();
		if(diffuse.r <=0 && diffuse.g <=0 && diffuse.b <=0 && diffuse.a <=0) 
			return false;
		if(GetAnimatedValue() <= 0) return false;
		if(mfBrightness <= 0) return false;

		return mbIsVisible; 
	}

	cColor iLight::GetColor() const
	{
		const cColor& diffuse = GetDiffuseColor();
		return cColor(diffuse.r * mfBrightness, diffuse.g * mfBrightness, diffuse.b * mfBrightness, diffuse.a);
	}

	//-----------------------------------------------------------------------


	void iLight::SetDiffuseColor(cColor aColor)
	{
		const cColor was = GetDiffuseColor();
		const bool bWasVisble = (was.r >0 || was.g >0 || was.b >0 || was.a >0);

		// A DRIVE, not an authoring write. Scripts, fades and flicker all come
		// through here, and they mean "the light looks like this now" -- so it
		// is expressed as a scale over the authored colour. Author a colour with
		// SetTuning instead.
		const cLightTuningState& authored = mState.mTuning;
		const float channelsAuthored[4] = { authored.mDiffuseColor.r, authored.mDiffuseColor.g,
											authored.mDiffuseColor.b, authored.mDiffuseColor.a };
		const float channelsWanted[4] = { aColor.r, aColor.g, aColor.b, aColor.a };

		// A channel the tuning authored at zero has no ratio to scale, so a
		// non-zero request there can only be expressed outright.
		float scale[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
		bool bNeedsAbsolute = false;
		for(int i=0; i<4; ++i)
		{
			if(DeriveLightColorScale(channelsAuthored[i], channelsWanted[i], &scale[i])==false)
				bNeedsAbsolute = true;
		}

		if(bNeedsAbsolute)
		{
			mState.mColorDrive.mbColorAbsolute = true;
			mState.mColorDrive.mAbsoluteColor = aColor;
		}
		else
		{
			mState.mColorDrive.mbColorAbsolute = false;
			mState.mColorDrive.mColorScale = cColor(scale[0], scale[1], scale[2], scale[3]);
		}

		// The reach may follow the colour, so the bounds can move with it.
		OnTuningChanged();

		const bool bVisible = (aColor.r >0 || aColor.g >0 || aColor.b >0 || aColor.a >0);
		
		//Check if the light changed its visibility
		if(mbIsVisible && bVisible != bWasVisble)
		{
			OnChangeVisible();
		}

		OnSetDiffuse();
	}

	//-----------------------------------------------------------------------

	void iLight::UpdateLight(float afTimeStep)
	{	
		/////////////////////////////////////////////
		// Fade
		if(mfFadeTime>0)
		{
			//Log("Fading: %f / %f\n",afTimeStep,mfFadeTime);

			SetAnimatedValue(GetAnimatedValue() + mfIntensityAdd*afTimeStep);

			cColor faded = GetDiffuseColor();
			faded.r += mColAdd.r*afTimeStep;
			faded.g += mColAdd.g*afTimeStep;
			faded.b += mColAdd.b*afTimeStep;
			faded.a += mColAdd.a*afTimeStep;
			SetDiffuseColor(faded);

			mfFadeTime-=afTimeStep;

			//Set the dest values.
			if(mfFadeTime<=0)
				ApplyFadeDestination();
		}

		/////////////////////////////////////////////
		// Flickering
		if(mbFlickering && mfFadeTime<=0)
		{	
			//////////////////////
			//On
			if(mbFlickerOn)
			{
				if(mfFlickerTime >= mfFlickerStateLength)
				{
					mbFlickerOn = false;
					if(!mbFlickerFade)
					{
						SetDiffuseColor(mFlickerOffColor);
						// Level 0: the authored flicker off intensity.
						SetLevel(0.0f);
					}
					else
					{
						FadeTo(mFlickerOffColor, GetFlickerOffValue(),
							cMath::RandRectf(mfFlickerOffFadeMinLength, mfFlickerOffFadeMaxLength));
					}
					//Sound
					if(msFlickerOffSound!=""){
						cSoundEntity *pSound = mpWorld->CreateSoundEntity("FlickerOff",
																			msFlickerOffSound,true);
						if(pSound)
						{
							pSound->SetIsSaved(false);
							pSound->SetPosition(GetWorldPosition());
						}
					}

					OnFlickerOff();

					mfFlickerTime =0;
					mfFlickerStateLength = cMath::RandRectf(mfFlickerOffMinLength,mfFlickerOffMaxLength);
				}
			}
			//////////////////////
			//Off
			else 
			{
				if(mfFlickerTime >= mfFlickerStateLength)
				{
					mbFlickerOn = true;
					if(!mbFlickerFade)
					{
						SetColorDrive(mFlickerOnColorDrive);
						SetLevel(mfFlickerOnLevel);
					}
					else
					{
						FadeTo(GetFlickerOnColor(), GetFlickerOnValue(),
							cMath::RandRectf(mfFlickerOnFadeMinLength, mfFlickerOnFadeMaxLength));
					}
					if(msFlickerOnSound!=""){
						cSoundEntity *pSound = mpWorld->CreateSoundEntity("FlickerOn", msFlickerOnSound,true);
						if(pSound)
						{
							pSound->SetIsSaved(false);
							pSound->SetPosition(GetWorldPosition());
						}
					}

					OnFlickerOn();

					mfFlickerTime =0;
					mfFlickerStateLength = cMath::RandRectf(mfFlickerOnMinLength,mfFlickerOnMaxLength);
				}
			}

			mfFlickerTime += afTimeStep;
		}

		/*Log("Time: %f Length: %f FadeTime: %f Color: (%f %f %f %f)\n",mfFlickerTime, mfFlickerStateLength,
		mfFadeTime,
		diffuse.r,diffuse.g,
		diffuse.b,diffuse.a);*/
	}

	//-----------------------------------------------------------------------

	void iLight::FadeTo(const cColor& aCol, float afIntensity, float afTime)
	{
		if(afTime<=0) afTime = 0.0001f;

		mfFadeTime = afTime;
		mfFadeDuration = afTime;

		const cColor from = GetDiffuseColor();
		mColAdd.r = (aCol.r - from.r)/afTime;
		mColAdd.g = (aCol.g - from.g)/afTime;
		mColAdd.b = (aCol.b - from.b)/afTime;
		mColAdd.a = (aCol.a - from.a)/afTime;

		mfIntensityAdd = (afIntensity - GetAnimatedValue())/afTime;

		mfDestIntensity = afIntensity;
		mDestCol = aCol;
	}

	void iLight::ApplyFadeDestination()
	{
		mfFadeTime = 0;
		SetDiffuseColor(mDestCol);
		SetAnimatedValue(mfDestIntensity);
	}

	void iLight::SnapFadeToDestination()
	{
		if(mfFadeTime<=0) return;
		ApplyFadeDestination();
	}

	void iLight::StopFading()
	{
		mfFadeTime =0;
	}

	bool iLight::IsFading()
	{
		return mfFadeTime != 0;
	}

	//-----------------------------------------------------------------------

	void iLight::SetFlickerActive(bool abX)
	{
		mbFlickering = abX;
	}

	void iLight::SetFlicker(const cColor& aOffCol, float afOffIntensity,
		float afOnMinLength, float afOnMaxLength,const tString &asOnSound,const tString &asOnPS,
		float afOffMinLength, float afOffMaxLength,const tString &asOffSound,const tString &asOffPS,
		bool abFade,	float afOnFadeMinLength, float afOnFadeMaxLength, 
						float afOffFadeMinLength, float afOffFadeMaxLength)
	{
		mFlickerOffColor = aOffCol;
		{
			cLightTuningState& tuning = mState.mTuning;
			tuning.mfOffValue = afOffIntensity;
			InvalidateResolved();
		}

		mfFlickerOnMinLength = afOnMinLength;
		mfFlickerOnMaxLength = afOnMaxLength;
		msFlickerOnSound = asOnSound;
		msFlickerOnPS = asOnPS;

		mfFlickerOffMinLength = afOffMinLength;
		mfFlickerOffMaxLength = afOffMaxLength;
		msFlickerOffSound = asOffSound;
		msFlickerOffPS = asOffPS;

		mbFlickerFade = abFade;

		mfFlickerOnFadeMinLength = afOnFadeMinLength;
		mfFlickerOnFadeMaxLength = afOnFadeMaxLength;
		mfFlickerOffFadeMinLength = afOffFadeMinLength;
		mfFlickerOffFadeMaxLength = afOffFadeMaxLength;

		// The drive, not the resolved colour, so the ON colour tracks later
		// authoring writes the same way the ON level does.
		mFlickerOnColorDrive = mState.mColorDrive;
		// Wherever the light sits now is the ON state, expressed as a level.
		mfFlickerOnLevel = mState.mfLevel;

		mbFlickerOn = true;
		mfFlickerTime =0;

		mfFadeTime =0;

		mfFlickerStateLength = cMath::RandRectf(mfFlickerOnMinLength,mfFlickerOnMaxLength);
	}

	//-----------------------------------------------------------------------
	
	bool iLight::CheckObjectIntersection(iRenderable *apObject)
	{
		//Log("------ Checking %s with light %s -----\n",apObject->GetName().c_str(), GetName().c_str());
		//Log(" BV: min: %s max: %s\n",	apObject->GetBoundingVolume()->GetMin().ToString().c_str(),
		//								apObject->GetBoundingVolume()->GetMax().ToString().c_str());
		
		//////////////////////////////////////////////////////////////
		// If the lights cast shadows, cull objects that are in shadow
		if(GetCastShadows())
		{
			return CollidesWithBV(apObject->GetBoundingVolume());
		}
		/////////////////////////////////////////////////
		//Light is not in shadow, do not do any culling
		else
		{
			//Log("No shadow, using BV\n");
			return CollidesWithBV(apObject->GetBoundingVolume());
		}

				
	}

	//-----------------------------------------------------------------------

	void iLight::SetWorld(cWorld *apWorld)
	{
		mpWorld = apWorld;
		OnTuningChanged();
	}

	//-----------------------------------------------------------------------

	void iLight::InvalidateResolved()
	{
		mbResolvedDirty = true;
	}

	//-----------------------------------------------------------------------

	const cLightTuningState& iLight::Resolved() const
	{
		if(mbResolvedDirty==false) return mResolved;

		const cLightTuningState& authored = mState.mTuning;
		mResolved = authored;

		// Colour first: a derived reach is a function of it.
		if(mState.mColorDrive.mbColorAbsolute)
		{
			mResolved.mDiffuseColor = mState.mColorDrive.mAbsoluteColor;
		}
		else
		{
			mResolved.mDiffuseColor.r = authored.mDiffuseColor.r * mState.mColorDrive.mColorScale.r;
			mResolved.mDiffuseColor.g = authored.mDiffuseColor.g * mState.mColorDrive.mColorScale.g;
			mResolved.mDiffuseColor.b = authored.mDiffuseColor.b * mState.mColorDrive.mColorScale.b;
			mResolved.mDiffuseColor.a = authored.mDiffuseColor.a * mState.mColorDrive.mColorScale.a;
		}

		// The level animates the intensity; a derived reach follows it.
		const float fAnimated = ResolveLightLevelValue(authored.mfOnValue, authored.mfOffValue,
														mState.mfLevel);
		mResolved.mfIntensity = fAnimated;
		mResolved.mfReach = authored.mbReachFollowsIntensity
			? DeriveLightReach(fAnimated, mResolved.mDiffuseColor.r,
								mResolved.mDiffuseColor.g, mResolved.mDiffuseColor.b)
			: authored.mfReach;

		mbResolvedDirty = false;
		return mResolved;
	}

	//-----------------------------------------------------------------------

	void iLight::OnTuningChanged()
	{
		InvalidateResolved();
		OnResolvedTuningChanged();
		mbUpdateBoundingVolume = true;

		//This is so that the render container is updated.
		SetTransformUpdated();
	}

	//-----------------------------------------------------------------------

	void iLight::SetTuning(const cLightTuningState& aTuning)
	{
		mState.mTuning = aTuning;
		OnTuningChanged();
	}

	//-----------------------------------------------------------------------

	void iLight::SetCastShadows(bool afX)
	{
		cLightTuningState& tuning = mState.mTuning;
		if(tuning.mbCastShadows == afX) return;

		tuning.mbCastShadows = afX;
		InvalidateResolved();
	}

	//-----------------------------------------------------------------------

	void iLight::SetDefaultDiffuseColor(const cColor& aColor)
	{
		mState.mTuning.mDefaultDiffuseColor = aColor;
		InvalidateResolved();
	}

	//-----------------------------------------------------------------------

	void iLight::SetIntensity(float afX)
	{ 
		cLightTuningState& tuning = mState.mTuning;
		if(tuning.mfIntensity == afX) return;

		// Authoring the animated intensity re-bases the level: the light now
		// sits at its own authored ON value.
		tuning.mfIntensity = afX;
		tuning.mfOnValue = afX;
		mState.mfLevel = 1.0f;
		OnTuningChanged();
	}

	//-----------------------------------------------------------------------

	void iLight::SetReachFollowsIntensity(bool abX)
	{
		cLightTuningState& tuning = mState.mTuning;
		if(tuning.mbReachFollowsIntensity == abX) return;

		// The derivation is applied when the tuning resolves, so there is
		// nothing to recompute here.
		tuning.mbReachFollowsIntensity = abX;
		OnTuningChanged();
	}

	//-----------------------------------------------------------------------

	void iLight::SetRadius(float afX)
	{
		cLightTuningState& tuning = mState.mTuning;
		if (tuning.mfReach == afX) return;

		// An authored reach stops following the intensity, as in the loader.
		tuning.mfReach = afX;
		tuning.mbReachFollowsIntensity = false;
		OnTuningChanged();
	}

	//-----------------------------------------------------------------------

	float iLight::GetAnimatedValue() const
	{
		return Resolved().mfIntensity;
	}

	// Fades, flicker and scripts come through here. They move the level rather
	// than the authored numbers.
	void iLight::SetAnimatedValue(float afX)
	{
		const cLightTuningState& tuning = mState.mTuning;

		float fLevel = 1.0f;
		if(DeriveLightLevel(tuning.mfOnValue, tuning.mfOffValue, afX, &fLevel))
		{
			if(mState.mfLevel == fLevel) return;
			mState.mfLevel = fLevel;
			OnTuningChanged();
			return;
		}

		// No authored range to scale against -- a light the map authored dark.
		// Author the value instead and put the level back at 1.
		mState.mfLevel = 1.0f;
		SetIntensity(afX);
	}

	//-----------------------------------------------------------------------

	float iLight::GetFlickerOffValue() const
	{
		return mState.mTuning.mfOffValue;
	}

	cColor iLight::GetFlickerOnColor() const
	{
		if(mFlickerOnColorDrive.mbColorAbsolute) return mFlickerOnColorDrive.mAbsoluteColor;

		const cColor& authored = mState.mTuning.mDiffuseColor;
		const cColor& scale = mFlickerOnColorDrive.mColorScale;
		return cColor(authored.r*scale.r, authored.g*scale.g, authored.b*scale.b, authored.a*scale.a);
	}

	void iLight::SetColorDrive(const cLightColorDrive& aDrive)
	{
		const bool bWasVisible = IsVisible();

		mState.mColorDrive = aDrive;

		// The reach may follow the colour, so the bounds can move with it.
		OnTuningChanged();

		if(mbIsVisible && IsVisible() != bWasVisible)
			OnChangeVisible();

		OnSetDiffuse();
	}

	//-----------------------------------------------------------------------

	float iLight::GetFlickerOnValue() const
	{
		const cLightTuningState& tuning = mState.mTuning;
		return ResolveLightLevelValue(tuning.mfOnValue, tuning.mfOffValue, mfFlickerOnLevel);
	}

	//-----------------------------------------------------------------------

	void iLight::SetLevel(float afLevel)
	{
		if(mState.mfLevel == afLevel) return;

		mState.mfLevel = afLevel;
		OnTuningChanged();
	}

	//-----------------------------------------------------------------------

	void iLight::SetSourceRadius(float afX)
	{
		cLightTuningState& tuning = mState.mTuning;
		if (tuning.mfSourceRadius == afX) return;

		tuning.mfSourceRadius = afX;
		InvalidateResolved();
	}

	//-----------------------------------------------------------------------

	void iLight::UpdateLogic(float afTimeStep)
	{
		UpdateLight(afTimeStep);
		if(mfFadeTime>0 || mbFlickering)
		{
			mbUpdateBoundingVolume = true;
			
			//This is so that the render container is updated.
			//SetTransformUpdated();
		}
	}

	//-----------------------------------------------------------------------

	cBoundingVolume* iLight::GetBoundingVolume()
	{
		if(mbUpdateBoundingVolume)
		{
			UpdateBoundingVolume();
			mbUpdateBoundingVolume = false;
		}

		return &mBoundingVolume;
	}
	
	//-----------------------------------------------------------------------

	cMatrixf* iLight::GetModelMatrix(cFrustum* apFrustum)
	{
		return &GetWorldMatrix();
	}
	
	//-----------------------------------------------------------------------
	
	//-----------------------------------------------------------------------

	void iLight::SetFalloffMap(Image* apImage)
	{
		m_falloffMap = SharedResourceHandle<Image>(mpTextureManager, apImage); // adopt transferred ref
	}

	Image* iLight::GetFalloffImage() const
	{
		return m_falloffMap.Get();
	}

	void iLight::SetGoboTexture(Image* apImage)
	{
		m_goboImage = SharedResourceHandle<Image>(mpTextureManager, apImage); // adopt transferred ref
	}

	Image* iLight::GetGoboImage() const
	{
		return m_goboImage.Get();
	}

	//-----------------------------------------------------------------------

	void iLight::AddShadowCaster(iRenderable *apObject)
	{
		m_mapShadowCasterCache.insert(tShadowCasterCacheMap::value_type(apObject, apObject->GetTransformUpdateCount()));
	}
	
	bool iLight::ShadowCasterIsValid(iRenderable *apObject)
	{
		tShadowCasterCacheMapIt it = m_mapShadowCasterCache.find(apObject);
		if(it == m_mapShadowCasterCache.end()) return false;

		return it->second == apObject->GetTransformUpdateCount();
	}
	
	bool iLight::ShadowCastersAreUnchanged(const tRenderableVec &avObjects)
	{
		size_t lDynObjectCount=0;
		for(size_t i=0; i<avObjects.size(); ++i)
		{
			iRenderable *pObject = avObjects[i];
			if(pObject->IsStatic()==false)
			{
				lDynObjectCount++;
				if(ShadowCasterIsValid(avObjects[i])==false)
				{
					return false;
				}
			}
		}
		
		if(lDynObjectCount != m_mapShadowCasterCache.size()) return false;
		
		return true;
	}

	void iLight::SetShadowCasterCacheFromVec(const tRenderableVec &avObjects)
	{
		m_mapShadowCasterCache.clear();

		for(size_t i=0; i<avObjects.size(); ++i)
		{
			if(avObjects[i]->IsStatic()==false) AddShadowCaster(avObjects[i]);
		}
	}
	
	void iLight::ClearShadowCasterCache()
	{
		m_mapShadowCasterCache.clear();
	}

	//-----------------------------------------------------------------------

	void iLight::LoadXMLProperties(const tString asFile)
	{
		tWString sPath = mpFileSearcher->GetFilePath(asFile);
		if(sPath != _W(""))
		{
			tinyxml2::XMLDocument *pDoc = hplNew( tinyxml2::XMLDocument,() );
			if(LoadXmlFile(*pDoc, sPath))
			{
				tinyxml2::XMLElement *pRootElem = pDoc->RootElement();

				tinyxml2::XMLElement *pMainElem = pRootElem->FirstChildElement("MAIN");
				if(pMainElem!=NULL)
				{
					SetCastShadows(GetAttributeBool(pMainElem, "CastsShadows", GetCastShadows()));

					cColor specular = GetDiffuseColor();
					specular.a = GetAttributeFloat(pMainElem, "Specular", specular.a);
					SetDiffuseColor(specular);

					tString sFalloffImage = GetAttributeString(pMainElem, "FalloffImage");
					Image *pImage = mpTextureManager->Create1DImage(sFalloffImage,false).Release();
					if(pImage) SetFalloffMap(pImage);

#ifdef AMFP
					mfBrightness = GetAttributeFloat(pMainElem, "Brightness", mfBrightness);
					mfFalloff = GetAttributeFloat(pMainElem, "Falloff", mfFalloff);
#endif

					ExtraXMLProperties(pMainElem);
				}
				else
				{
					Error("Cannot find main element in %s\n",asFile.c_str());
				}
			}
			else
			{
				Error("Couldn't load file '%s'\n",asFile.c_str());
			}
			hplDelete(pDoc);
		}
		else
		{
			Error("Couldn't find file '%s'\n",asFile.c_str());
		}

	}

	//-----------------------------------------------------------------------

	void iLight::AttachBillboard(cBillboard *apBillboard, const cColor &aBaseColor)
	{
		cLightBillboardConnection bbConnection;

		bbConnection.mpBillboard = apBillboard;
		bbConnection.mBaseColor = aBaseColor;

		const cColor& tint = GetDiffuseColor();
		apBillboard->SetColor(aBaseColor * cColor(tint.r,tint.g,tint.b,1));
		apBillboard->SetVisible(IsVisible());
		apBillboard->SetRenderSuppressed(true);

		mvBillboards.push_back(bbConnection);
	}

	//-----------------------------------------------------------------------

	void iLight::RemoveBillboard(cBillboard *apBillboard)
	{
		std::vector<cLightBillboardConnection>::iterator it = mvBillboards.begin();
		for(; it != mvBillboards.end(); ++it)
		{
			cLightBillboardConnection &bbConnection = *it;
			if(bbConnection.mpBillboard == apBillboard)
			{
				apBillboard->SetRenderSuppressed(false);
				mvBillboards.erase(it);
				break;
			}
		}
	}

	//-----------------------------------------------------------------------

	// The editor's path for a billboard whose ConnectLight resolves: it never
	// goes through AttachBillboard, so it is suppressed here too.
	void iLight::UpdateBillboard(cBillboard* apBillboard, const cColor& aBaseColor)
	{
		const cColor& tint = GetDiffuseColor();
		apBillboard->SetColor(aBaseColor * cColor(tint.r, tint.g, tint.b, 1));
		apBillboard->SetVisible(IsVisible());
		apBillboard->SetRenderSuppressed(true);
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PROTECTED METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	void iLight::OnFlickerOff()
	{
		//Particle system
		if(msFlickerOffPS!=""){
			cParticleSystem *pPS = mpWorld->CreateParticleSystem(GetName() + "_PS", msFlickerOffPS, cVector3f(1,1,1));
			if(pPS) pPS->SetMatrix(GetWorldMatrix());
		}
	}

	//-----------------------------------------------------------------------

	void iLight::OnFlickerOn()
	{
		//Particle system
		if(msFlickerOnPS!=""){
			cParticleSystem *pPS = mpWorld->CreateParticleSystem(GetName() + "_PS", msFlickerOnPS, cVector3f(1,1,1));
			if(pPS) pPS->SetMatrix(GetWorldMatrix());
		}

	}

	//-----------------------------------------------------------------------

	void iLight::OnSetDiffuse()
	{
		const cColor tint = GetDiffuseColor();
		for(size_t i =0; i<mvBillboards.size(); ++i)
		{
			mvBillboards[i].mpBillboard->SetColor( mvBillboards[i].mBaseColor * cColor(tint.r,tint.g,tint.b,1));
		}
	}

	
	//-----------------------------------------------------------------------

}

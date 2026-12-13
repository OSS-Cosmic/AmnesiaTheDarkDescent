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

#include "resources/LanguageFile.h"
#include "system/String.h"
#include "system/LowLevelSystem.h"
#include "resources/FileSearcher.h"
#include <tinyxml2.h>

#include "resources/Resources.h"
#include "resources/FileSearcher.h"
#include "system/Platform.h"

namespace hpl {

	//////////////////////////////////////////////////////////////////////////
	// CONSTRUCTORS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------
	
	cLanguageFile::cLanguageFile(cResources *apResources)
	{
		mpResources = apResources;
	}

	//-----------------------------------------------------------------------

	cLanguageFile::~cLanguageFile()
	{
		for (auto* p : m_mapCategories | std::views::values) hplDelete(p);
		m_mapCategories.clear();
	}

	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PUBLIC METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------
	
	bool cLanguageFile::AddFromFile(const tWString& asFile, bool abAddResourceDirs, const tWString& asAltPath, const tString& asResourceScope)
	{
		const bool bLog =false;
		// Collapse whitespace like the old TinyXML default did — wrapped entry
		// text must not keep literal newlines/indentation (only [br] breaks lines).
		tinyxml2::XMLDocument *pDoc = hplNew(tinyxml2::XMLDocument,(true, tinyxml2::COLLAPSE_WHITESPACE) );

		tWString sPath = asFile;
		if (asAltPath.length() > 0 && cPlatform::FileExists(asAltPath + asFile)) {
			sPath = asAltPath + asFile;
		}

		FILE *pFile = cPlatform::OpenFile(sPath, _W("rb"));
		bool bRet = false;
		if (pFile!=NULL) {
			bRet = (pDoc->LoadFile(pFile) == tinyxml2::XML_SUCCESS);
			fclose(pFile);
		}

		if (!bRet)
		{
			hplDelete(pDoc);
			Error("Couldn't load language file '%ls'\n",asFile.c_str());
			return false;
		}

		if(bLog) Log("Loading lang file '%ls'\n---------------------\n",asFile.c_str());

		tinyxml2::XMLElement *pRootElem = pDoc->FirstChildElement();

		///////////////////////////
		//Iterate the resources
		if(abAddResourceDirs)
		{
			tinyxml2::XMLElement *pResourceElem = pRootElem->FirstChildElement("RESOURCES");
			if(pResourceElem)
			{
				tinyxml2::XMLElement *pDirElem = pResourceElem->FirstChildElement("Directory");
				for(; pDirElem != NULL; pDirElem = pDirElem->NextSiblingElement("Directory"))
				{
						tString sPath = pDirElem->Attribute("Path");
						if(sPath==""){
							continue;
						}

						bool bAddSubDirs = cString::ToBool(pDirElem->Attribute("AddSubDirs"), true);

						if(sPath[0]=='/' || sPath[0]=='\\') sPath = cString::Sub(sPath, 1);
#ifndef HPL_MINIMAL
						//Log("Adding lang path: '%s' %d\n", sPath.c_str(), bAddSubDirs);
						if (asAltPath.length()) {
							mpResources->AddResourceDir(asAltPath + cString::To16Char(sPath),bAddSubDirs,"*.*",klFileSearchDefaultPriority,asResourceScope);
						}
						mpResources->AddResourceDir(cString::To16Char(sPath),bAddSubDirs,"*.*",klFileSearchDefaultPriority,asResourceScope);
#endif
				}
			}
			else
			{
				Warning("No resources element found in '%ls'\n",asFile.c_str());
			}
		}

		
		///////////////////////////
		//Iterate the categories
        tinyxml2::XMLElement *pCatElem = pRootElem->FirstChildElement("CATEGORY");
		for(; pCatElem != NULL; pCatElem = pCatElem->NextSiblingElement("CATEGORY"))
		{
			tString sCatName = pCatElem->Attribute("Name");

			/////////////////////////////////
			//Get the category or create if it does not exist
            cLanguageCategory *pCategory;
			tLanguageCategoryMapIt CatIt = m_mapCategories.find(sCatName);
			if(CatIt == m_mapCategories.end())
			{
				pCategory = hplNew( cLanguageCategory, () );
				m_mapCategories.insert(tLanguageCategoryMap::value_type(sCatName, pCategory));
				
				if(bLog) Log("Creating category '%s'\n",sCatName.c_str());
			}
			else
			{
				pCategory = CatIt->second;

				if(bLog) Log("Got existing category '%s'\n",sCatName.c_str());
			}

			
			///////////////////////////
            //Iterate the entries
			tinyxml2::XMLElement *pEntryElem = pCatElem->FirstChildElement("Entry");
			for(; pEntryElem != NULL; pEntryElem = pEntryElem->NextSiblingElement("Entry"))
			{
				tString sEntryName = pEntryElem->Attribute("Name");
				
				///////////////////////////////////
				//Check if the entry already exists, if so, just continue.
				if(pCategory->m_mapEntries.find(sEntryName) != pCategory->m_mapEntries.end())
				{
					if(bLog) Log("Entry '%s' already exist!\n",sEntryName.c_str());

					continue;
				}
				
				////////////////////////
				//Create entry
				cLanguageEntry *pEntry = hplNew( cLanguageEntry, () );
				
				if(bLog) Log("Creating Entry '%s'\n",sEntryName.c_str());


				////////////////////////
				//Add Text
				if(pEntryElem->FirstChild())
				{
					tinyxml2::XMLText *pTextNode = pEntryElem->FirstChild()->ToText();
					if(pTextNode)
					{
						//pEntry->msText = pTextNode->Value();
						//pEntry->msText = cString::ReplaceStringTo(pEntry->msText,"[br]","\n");

						tString sString = pTextNode->Value();
						pEntry->mwsText = _W("");

						//if(sCatName == "TEST") Log("String: '%s' %d\n",sString.c_str(),sString.size());

						for(size_t i=0; i< sString.length(); ++i)
						{
							unsigned char c = sString[i];
							if(c=='[')
							{
								bool bFoundCommand = true;
								tString sCommand = "";
								int lCount =1;

								while(sString[i+lCount] != ']' && i+lCount<sString.length() && lCount < 16)
								{
									sCommand += sString[i+lCount];
									lCount++;
								}

								if(sCommand=="br")
								{
									pEntry->mwsText += _W('\n');
								}
								else if(sCommand[0]=='u')
								{
									int lNum = cString::ToInt(sCommand.substr(1).c_str(),0);	
									pEntry->mwsText += (wchar_t)lNum;
								}
								else
								{
									bFoundCommand = false;
								}

								//Go forward or add [ to string
								if(bFoundCommand)
								{
									i += lCount;
								}
								else
								{
									pEntry->mwsText += sString[i];
								}
							}
							//Decode UTF-8!
							//Handles 1-4 byte sequences; previously only 2 byte sequences
							//were handled, so 3 byte chars (e.g. U+201E) ate the next letter.
							else if(c >= 128)
							{
								int lExtraBytes = 0;
								int lNum = 0;
								if((c & 0xE0) == 0xC0)		{ lExtraBytes = 1; lNum = c & 0x1f; } // 110xxxxx
								else if((c & 0xF0) == 0xE0)	{ lExtraBytes = 2; lNum = c & 0x0f; } // 1110xxxx
								else if((c & 0xF8) == 0xF0)	{ lExtraBytes = 3; lNum = c & 0x07; } // 11110xxx

								//Make sure the continuation bytes are really there
								bool bValid = lExtraBytes > 0 && i + lExtraBytes < sString.length();
								for(int j = 1; bValid && j <= lExtraBytes; ++j)
								{
									unsigned char cNext = sString[i + j];
									if((cNext & 0xC0) != 0x80)
										bValid = false;
									else
										lNum = (lNum << 6) | (cNext & 0x3f);
								}

								if(bValid)
								{
									//A 16 bit wchar_t (Windows) can not hold chars outside the BMP.
									if(sizeof(wchar_t) < 4 && lNum > 0xFFFF)
										lNum = '?';
									pEntry->mwsText += (wchar_t)lNum;
									i += lExtraBytes;
								}
								else
								{
									//Not valid UTF-8, treat it as a Latin-1 char.
									pEntry->mwsText += (wchar_t)c;
								}
							}
							else
							{
								//if(sCatName == "TEST") Log(" %d: %c | %d\n",i,c,c);
								pEntry->mwsText += c;
								//if(sCatName == "TEST") Log(" '%s'\n",cString::To8Char(pEntry->mwsText).c_str());
							}
						}

					}
				}
				//////////
				// No text found, add no text.
				else
				{
					pEntry->mwsText = _W("");
				}

				//if(sE == "Motion blur:") Log("After String: '%s'\n",cString::To8Char(pEntry->mwsText).c_str());

				std::pair<tLanguageEntryMap::iterator,bool> ret = pCategory->m_mapEntries.insert(tLanguageEntryMap::value_type(sEntryName,pEntry));
				if(ret.second==false){
					Warning("Language entry '%s' in category '%s' already exists!\n",sEntryName.c_str(), sCatName.c_str());
					hplDelete(pEntry);
				}
			}
		}

		hplDelete(pDoc);

		/*{
			FILE *pFile = fopen("raw_lang_text.txt","w+");
			
			tLanguageCategoryMapIt CatIt = m_mapCategories.begin();
			for(; CatIt != m_mapCategories.end(); ++CatIt)
			{
				cLanguageCategory *pCategory = CatIt->second;
				tLanguageEntryMapIt EntryIt = pCategory->m_mapEntries.begin();
                for(; EntryIt != pCategory->m_mapEntries.end(); ++EntryIt)				
				{
					cLanguageEntry *pEntry = EntryIt->second;
					fputs(cString::To8Char(pEntry->mwsText + _W("\n\n")).c_str(), pFile);
				}
			}
			
			fclose(pFile);
		}*/


		return true;
	}

	//-----------------------------------------------------------------------

	const tWString* cLanguageFile::FindTranslation(const tString& asCat, const tString& asName)
	{
		tLanguageCategoryMapIt CatIt = m_mapCategories.find(asCat);
		if(CatIt == m_mapCategories.end()) return NULL;

		tLanguageEntryMapIt EntryIt = CatIt->second->m_mapEntries.find(asName);
		if(EntryIt == CatIt->second->m_mapEntries.end()) return NULL;

		return &EntryIt->second->mwsText;
	}

	//-----------------------------------------------------------------------

	const tWString& cLanguageFile::Translate(const tString& asCat, const tString& asName)
	{
		tLanguageCategoryMapIt CatIt = m_mapCategories.find(asCat);
		if(CatIt == m_mapCategories.end())
		{
			Warning("Could not find language file category '%s'\n",asCat.c_str());
			return mwsEmpty;
		}
		
        cLanguageCategory *pCategory = CatIt->second;
		tLanguageEntryMapIt EntryIt = pCategory->m_mapEntries.find(asName);
		if(EntryIt == pCategory->m_mapEntries.end())
		{
			Warning("Could not find language file entry '%s'\n",asName.c_str());
			return mwsEmpty;
		}

		cLanguageEntry *pEntry = EntryIt->second;

		return pEntry->mwsText;
	}
	
	//-----------------------------------------------------------------------

	//////////////////////////////////////////////////////////////////////////
	// PRIVATE METHODS
	//////////////////////////////////////////////////////////////////////////

	//-----------------------------------------------------------------------

	
	//-----------------------------------------------------------------------
}

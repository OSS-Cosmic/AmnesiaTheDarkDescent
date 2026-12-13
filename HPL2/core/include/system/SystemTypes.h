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

#ifndef HPL_SYSTEM_TYPES_H
#define HPL_SYSTEM_TYPES_H

#include <stdio.h>
#include <string>
#include <set>
#include <vector>
#include <deque>
#include <algorithm>
#include <ranges>
#include <span>
#include <utility>

#pragma warning( disable : 4996 ) //disable unsafe warning!

#include "system/Container.h"

namespace hpl {

	//////////////////////////////////////////////////
	///////// TYPES //////////////////////////////////
	//////////////////////////////////////////////////

	#define eFlagBit_None	(0x00000000)
	#define eFlagBit_All	(0xFFFFFFFF)

	#define eFlagBit_0		(0x00000001)
	#define eFlagBit_1		(0x00000002)
	#define eFlagBit_2		(0x00000004)
	#define eFlagBit_3		(0x00000008)
	#define eFlagBit_4		(0x00000010)
	#define eFlagBit_5		(0x00000020)
	#define eFlagBit_6		(0x00000040)
	#define eFlagBit_7		(0x00000080)
	#define eFlagBit_8		(0x00000100)
	#define eFlagBit_9		(0x00000200)
	#define eFlagBit_10		(0x00000400)
	#define eFlagBit_11		(0x00000800)
	#define eFlagBit_12		(0x00001000)
	#define eFlagBit_13		(0x00002000)
	#define eFlagBit_14		(0x00004000)
	#define eFlagBit_15		(0x00008000)

	#define _W(t) L ## t

	//--------------------------------------------------------

	enum ePlatform
	{
		ePlatform_Win32,
		ePlatform_Linux,
		ePlatform_Mac,

		ePlatform_LastEnum
	};

	//--------------------------------------------------------
	
	enum eSystemPath
	{
		eSystemPath_Personal,
		eSystemPath_LastEnum
	};

	//--------------------------------------------------------

    typedef unsigned int tFlag;

	typedef std::string tString;
	
	typedef std::vector<tString> tStringList;
	typedef tStringList::iterator tStringListIt;

	typedef std::vector<tString> tStringVec;
	typedef tStringVec::iterator tStringVecIt;

	typedef std::set<tString> tStringSet;
	typedef tStringSet::iterator tStringSetIt;

	
	//--------------------------------------------------------

	typedef std::wstring tWString;
	typedef std::vector<tWString> tWStringList;
	typedef tWStringList::iterator tWStringListIt;

	typedef std::vector<tWString> tWStringVec;
	typedef tWStringVec::iterator tWStringVecIt;

	typedef std::set<tWString> tWStringSet;
	typedef tWStringSet::iterator tWStringSetIt;

	//--------------------------------------------------------

	
	typedef std::vector<unsigned char> tByteVec;
	typedef tByteVec::iterator tByteVecIt;

	typedef std::vector<unsigned int> tUIntVec;
	typedef tUIntVec::iterator tUIntVecIt;

	typedef std::vector<int> tIntVec;
	typedef tIntVec::iterator tIntVecIt;

	typedef std::vector<int> tIntList;
	typedef tIntList::iterator tIntListIt;

	typedef std::vector<float> tFloatVec;
	typedef tFloatVec::iterator tFloatVecIt;

	typedef std::vector<float> tFloatList;
	typedef tFloatList::iterator tFloatListIt;

	typedef std::vector<double> tDoubleVec;
	typedef tDoubleVec::iterator tDoubleVecIt;

	typedef std::vector<double> tDoubleList;
	typedef tDoubleList::iterator tDoubleListIt;

	typedef std::vector<float*> tFloatPtrVec;
	typedef tFloatPtrVec::iterator tFloatPtrVecIt;

	typedef std::vector<float*> tFloatPtrList;
	typedef tFloatPtrList::iterator tFloatPtrListIt;

	typedef std::vector<unsigned int> tUIntList;
	typedef tUIntList::iterator tUIntListIt;

	typedef std::vector<bool> tBoolList;
	typedef tBoolList::iterator tBoolListIt;

	typedef std::vector<bool> tBoolVec;
	typedef tBoolVec::iterator tBoolVecIt;

	typedef std::vector<wchar_t> tWCharVec;
	typedef tWCharVec::iterator tWCharVecIt;


	typedef enum 
	{
		eMsgBoxType_Info,
		eMsgBoxType_Error,
		eMsgBoxType_Warning,
		eMsgBoxType_Default
	} eMsgBoxType;

	//--------------------------------------------------------

	class cVideoMode;

	typedef std::vector<cVideoMode>	tVideoModeVec;
	typedef tVideoModeVec::iterator tVideoModeVecIt;

	//--------------------------------------------------------

	//--------------------------------------------------------

	//////////////////////////////////////////////////
	///////// DEFINES ///////////////////////////////
	//////////////////////////////////////////////////

	//--------------------------------------------------------

	//--------------------------------------------------------

	//////////////////////////////////////////////////
	///////// CLASS //////////////////////////////
	//////////////////////////////////////////////////

	
	//--------------------------------------------------------

	class cDate
	{
	public:
		int seconds;
		int minutes;
		int hours;
		int month_day;
		int month;
		int year;
		int week_day;
		int year_day;

		cDate() : seconds(0), minutes(0), hours(0), month_day(0), month(0), year(0), week_day(0), year_day(0)
		{
		}
		
		tString ToString()
		{
			char buff[256];

			sprintf(buff,"%d/%d/%d %d:%02d:%02d",month_day,month,year,hours, minutes, seconds);
			
			return buff;
		}

		bool operator==(const cDate &aDate) const
		{
			if(	seconds == aDate.seconds &&
				minutes == aDate.minutes &&
				hours == aDate.hours &&
				month_day == aDate.month_day &&
				month == aDate.month &&
				year == aDate.year)
				{
					return true;
				}

			return false;
		}

		bool operator!=(const cDate &aDate) const
		{
			return !(*this == aDate);
		}

		bool operator>(const cDate &aDate) const
		{
			if(year > aDate.year) return true;
			else if(year < aDate.year) return false;

			if(month > aDate.month) return true;
			else if(month < aDate.month) return false;

			if(month_day > aDate.month_day) return true;
			else if(month_day < aDate.month_day) return false;

			if(hours > aDate.hours) return true;
			else if(hours < aDate.hours) return false;

			if(minutes > aDate.minutes) return true;
			else if(minutes < aDate.minutes) return false;

			if(seconds > aDate.seconds) return true;
			else if(seconds < aDate.seconds) return false;

			return false;
		}

		bool operator<(const cDate &aDate) const
		{
			if(year < aDate.year) return true;
			else if(year > aDate.year) return false;

			if(month < aDate.month) return true;
			else if(month > aDate.month) return false;

			if(month_day < aDate.month_day) return true;
			else if(month_day > aDate.month_day) return false;

			if(hours < aDate.hours) return true;
			else if(hours > aDate.hours) return false;

			if(minutes < aDate.minutes) return true;
			else if(minutes > aDate.minutes) return false;

			if(seconds < aDate.seconds) return true;
			else if(seconds > aDate.seconds) return false;

			return false;
		}
	};

	//--------------------------------------------------------

	template <class T>
	class cMemoryPool
	{
	public:
		//---------------------------------

		cMemoryPool(size_t alSize, T* (*apCreateFunc)())
		{
			mvData.resize(alSize,NULL);
			mlCurrentData = 0;

			mpCreateFunc = apCreateFunc;

			for(size_t i=0; i< mvData.size(); ++i)
			{
				if(mpCreateFunc)	mvData[i] = mpCreateFunc();
				else				mvData[i] = hplNew(T, () );
			}
		}

		//---------------------------------

		~cMemoryPool()
		{
			for(size_t i=0; i< mvData.size(); ++i) hplDelete(mvData[i]);
		}

		//---------------------------------

		T* Create()
		{
			T*  pData = mvData[mlCurrentData];

			if(mlCurrentData == mvData.size()-1)
			{
				size_t lNewSize = mvData.size() * 2;
				size_t lStart = mvData.size();
				mvData.resize(lNewSize);

				for(size_t i=lStart; i< mvData.size(); ++i)
				{
					if(mpCreateFunc)	mvData[i] = mpCreateFunc();
					else				mvData[i] = hplNew(T,());
				}

				++mlCurrentData;
			}
			else
			{
				++mlCurrentData;
			}

			return pData;
		}

		//---------------------------------

		void Release(T *apData)
		{
			if(mlCurrentData==0) return;

			--mlCurrentData;
			mvData[mlCurrentData] = apData;
		}

		//---------------------------------

		void ClearUnused()
		{
			for(size_t i=mlCurrentData+1; i< mvData.size(); ++i)
			{
				hplDelete(mvData[i]);
			}
			mvData.resize(mlCurrentData+1);
		}

		//---------------------------------

	private:
		std::vector<T*> mvData;

		size_t mlCurrentData;

		T* (*mpCreateFunc)(); 
	};

	//----------------------------------------------------------


};
#endif // HPL_SYSTEM_TYPES_H

/*
   AngelCode Scripting Library
   Copyright (c) 2020-2024 Andreas Jonsson

   This software is provided 'as-is', without any express or implied
   warranty. In no event will the authors be held liable for any
   damages arising from the use of this software.

   Permission is granted to anyone to use this software for any
   purpose, including commercial applications, and to alter it and
   redistribute it freely, subject to the following restrictions:

   1. The origin of this software must not be misrepresented; you
      must not claim that you wrote the original software. If you use
      this software in a product, an acknowledgment in the product
      documentation would be appreciated but is not required.

   2. Altered source versions must be plainly marked as such, and
      must not be misrepresented as being the original software.

   3. This notice may not be removed or altered from any source
      distribution.

   The original version of this library can be located at:
   http://www.angelcode.com/angelscript/

   Andreas Jonsson
   andreas@angelcode.com
*/


//
// as_callfunc_arm64.cpp
//
// These functions handle the actual calling of system functions on the arm64 platform
//
// Written by Max Waine in July 2020, based on as_callfunc_arm.cpp
//
// Adapted for Apple M1/M2 by Sam Tupy in Jan 2024
//
// ref for Apple ABI: https://developer.apple.com/documentation/xcode/writing-arm64-code-for-apple-platforms
//
// ALTERED SOURCE VERSION: backported from AngelScript 2.38.0 to AngelScript
// 2.24.1. Differences from upstream:
//  - uses the 2.24.1 internal structures (asCObjectType, no THISCALL_OBJFIRST/
//    OBJLAST conventions, no composite properties),
//  - 2.24.1 has no asOBJ_APP_CLASS_ALIGN8 flag, so types registered with
//    asOBJ_APP_CLASS_ALLFLOATS are treated as homogeneous float aggregates
//    (up to 4 floats). Structs of doubles are not supported by value,
//  - composite types larger than 16 bytes are passed by reference to a copy
//    as required by AAPCS64 (AS_LARGE_OBJS_PASSED_BY_REF), the copy is freed
//    by CallSystemFunction,
//  - composites/HFAs that do not fit in the remaining registers go entirely to
//    the stack and further arguments of that class no longer use registers,
//  - stack arguments are packed by natural alignment on Apple platforms and in
//    8 byte slots elsewhere,
//  - arguments smaller than 32 bits are sign/zero extended when passed in
//    registers as required by the Apple ABI.
//


#include "as_config.h"

#ifndef AS_MAX_PORTABILITY
#ifdef AS_ARM64

#include "as_callfunc.h"
#include "as_scriptengine.h"
#include "as_texts.h"
#include "as_tokendef.h"
#include "as_context.h"

#include <string.h>

// ARM64 targets use has no software floating-point ABI, it's all hardware (or totally disabled)

#define HFA_RET_REGISTERS   4 // s0-s3/d0-d3
#define GP_ARG_REGISTERS    8 // x0-x7
#define FLOAT_ARG_REGISTERS 8 // v0-v7
#define MAX_STACK_ARGS      64

BEGIN_AS_NAMESPACE

// x0-7:   Argument registers (pass params or return results. OK as volatile local variables)
// x8:     Indirect result register (e.g. address of large returned struct)
// x9-15:  Volatile local variable registers
// x16-17: Intra-procedure-call temporary registers
// x18:    Platform register (reserved for use of platform ABIs)
// x19-29: Non-volatile variable registers (must be saved and restored if modified)
// x29:    Frame pointer register
// x30:    Link register (where to return to)

extern "C" asQWORD CallARM64RetInMemory(
	const asQWORD *gpRegArgs,    asQWORD numGPRegArgs,
	const asQWORD *floatRegArgs, asQWORD numFloatRegArgs,
	const asQWORD *stackArgs,    asQWORD numStackArgs,
	void *retPointer,            asFUNCTION_t func
);
extern "C" double CallARM64Double(
	const asQWORD *gpRegArgs,    asQWORD numGPRegArgs,
	const asQWORD *floatRegArgs, asQWORD numFloatRegArgs,
	const asQWORD *stackArgs,    asQWORD numStackArgs,
	asFUNCTION_t func
);
extern "C" float CallARM64Float(
	const asQWORD *gpRegArgs,    asQWORD numGPRegArgs,
	const asQWORD *floatRegArgs, asQWORD numFloatRegArgs,
	const asQWORD *stackArgs,    asQWORD numStackArgs,
	asFUNCTION_t func
);
extern "C" asQWORD CallARM64(
	const asQWORD *gpRegArgs,    asQWORD numGPRegArgs,
	const asQWORD *floatRegArgs, asQWORD numFloatRegArgs,
	const asQWORD *stackArgs,    asQWORD numStackArgs,
	asFUNCTION_t func
);
extern "C" asQWORD CallARM64Ret128(
	const asQWORD *gpRegArgs,    asQWORD numGPRegArgs,
	const asQWORD *floatRegArgs, asQWORD numFloatRegArgs,
	const asQWORD *stackArgs,    asQWORD numStackArgs,
	asQWORD *higherQWORD,        asFUNCTION_t func
);
extern "C" void CallARM64RetHFA(
	const asQWORD *gpRegArgs,    asQWORD numGPRegArgs,
	const asQWORD *floatRegArgs, asQWORD numFloatRegArgs,
	const asQWORD *stackArgs,    asQWORD numStackArgs,
	asQWORD *hfaOut,             asFUNCTION_t func
);

// Accumulates the arguments according to AAPCS64 (with the Apple deviations)
struct asSARM64Args
{
	asQWORD gpRegArgs[GP_ARG_REGISTERS];
	asQWORD floatRegArgs[FLOAT_ARG_REGISTERS];
	asQWORD stackArgs[MAX_STACK_ARGS];
	asQWORD numGPRegArgs;
	asQWORD numFloatRegArgs;
	asUINT  stackBytes;
	bool    overflow;

	asSARM64Args()
	{
		memset(this, 0, sizeof(*this));
	}

	void PushStack(const void *src, asUINT size, asUINT align)
	{
#if !defined(__APPLE__)
		// Standard AAPCS64 uses 8 byte slots for everything on the stack
		size  = (size + 7) & ~7u;
		align = 8;
#endif
		if( align == 0 ) align = 1;
		stackBytes = (stackBytes + align - 1) & ~(align - 1);
		if( stackBytes + size > sizeof(stackArgs) )
		{
			overflow = true;
			return;
		}
		memcpy(((asBYTE*)stackArgs) + stackBytes, src, size);
		stackBytes += size;
	}

	// size is the natural size of the value (1, 2, 4 or 8 bytes)
	void PushGP(asQWORD value, asUINT size)
	{
		if( numGPRegArgs < GP_ARG_REGISTERS )
			gpRegArgs[numGPRegArgs++] = value;
		else
			PushStack(&value, size, size);
	}

	// size is 4 for float and 8 for double
	void PushFloat(asQWORD bits, asUINT size)
	{
		if( numFloatRegArgs < FLOAT_ARG_REGISTERS )
			floatRegArgs[numFloatRegArgs++] = bits;
		else
			PushStack(&bits, size, size);
	}

	// Composite type that is not an HFA and is at most 16 bytes
	void PushComposite(const void *src, asUINT size)
	{
		const asUINT qwords = (size + 7) / 8;
		if( numGPRegArgs + qwords <= GP_ARG_REGISTERS )
		{
			memcpy(&gpRegArgs[numGPRegArgs], src, size);
			numGPRegArgs += qwords;
		}
		else
		{
			// The composite is not split between registers and stack
			numGPRegArgs = GP_ARG_REGISTERS;

			// Composites are passed as an array of 64bit integers
			asQWORD tmp[2] = {0, 0};
			memcpy(tmp, src, size);
			PushStack(tmp, qwords * 8, 8);
		}
	}

	// Homogeneous floating-point aggregate with 'members' floats
	void PushFloatHFA(const asDWORD *src, asUINT members)
	{
		if( numFloatRegArgs + members <= FLOAT_ARG_REGISTERS )
		{
			for( asUINT i = 0; i < members; i++ )
				floatRegArgs[numFloatRegArgs++] = src[i];
		}
		else
		{
			// The HFA is not split between registers and stack
			numFloatRegArgs = FLOAT_ARG_REGISTERS;
			PushStack(src, members * sizeof(float), sizeof(float));
		}
	}

	asQWORD NumStackQWords() const
	{
		return (stackBytes + 7) / 8;
	}
};

//
// Returns the number of float members if the type is a homogeneous float aggregate
// that will be passed and returned in the floating point registers, otherwise 0
//
static asUINT GetFloatHFAMembers(const asCDataType &type)
{
	const asCObjectType *const ot = type.GetObjectType();

	if( ot == 0 ||
		!type.IsObject() ||
		type.IsObjectHandle() || type.IsReference() ||
		(ot->flags & asOBJ_APP_CLASS_ALLFLOATS) == 0 ||
		(ot->flags & COMPLEX_MASK) )
		return 0;

	const asUINT size = type.GetSizeInMemoryBytes();
	if( size == 0 || size > sizeof(float) * HFA_RET_REGISTERS || (size % sizeof(float)) != 0 )
		return 0;

	return size / sizeof(float);
}

// Read a primitive value from the script stack and extend values smaller than 32bit
static asQWORD ReadPrimitive(const asCDataType &type, const asDWORD *src, asUINT size)
{
	asQWORD value = 0;
	memcpy(&value, src, size > 8 ? 8 : size);
	switch( type.GetTokenType() )
	{
	case ttInt8:  value = (asQWORD)(asDWORD)(int)*(signed char*)src;  break;
	case ttInt16: value = (asQWORD)(asDWORD)(int)*(short*)src;        break;
	case ttUInt8:
	case ttBool:  value = *(asBYTE*)src;                              break;
	case ttUInt16: value = *(asWORD*)src;                             break;
	default: break;
	}
	return value;
}

asQWORD CallSystemFunctionNative(asCContext *context, asCScriptFunction *descr, void *obj, asDWORD *args, void *retPointer, asQWORD &retQW2)
{
	asCScriptEngine *engine = context->m_engine;
	const asSSystemFunctionInterface *const sysFunc = descr->sysFuncIntf;
	const asCDataType &retType = descr->returnType;
	asFUNCTION_t func = sysFunc->func;
	// The RETURNINMEM variants are always the base convention + 1
	int callConv = sysFunc->callConv & ~1;
	asQWORD retQW = 0;

	asSARM64Args a;

	if( callConv == ICC_THISCALL || callConv == ICC_VIRTUAL_THISCALL || callConv == ICC_CDECL_OBJFIRST )
	{
		// Add the object pointer as the first parameter
		a.PushGP((asQWORD)obj, sizeof(void*));
	}

	if( callConv == ICC_VIRTUAL_THISCALL )
	{
		// Get virtual function table from the object pointer
		asFUNCTION_t *vftable = *(asFUNCTION_t**)obj;
		func = vftable[FuncPtrToUInt(func)/sizeof(void*)];
	}

	asUINT argsPos = 0;
	for( asUINT n = 0; n < descr->parameterTypes.GetLength(); n++ )
	{
		const asCDataType &parmType = descr->parameterTypes[n];

		if( parmType.GetTokenType() == ttQuestion )
		{
			// Copy the reference and the type id as separate arguments
			a.PushGP(*(asQWORD*)&args[argsPos], sizeof(void*));
			argsPos += AS_PTR_SIZE;
			a.PushGP(args[argsPos], sizeof(int));
			argsPos += 1;
		}
		else if( parmType.IsReference() || parmType.IsObjectHandle() )
		{
			a.PushGP(*(asQWORD*)&args[argsPos], sizeof(void*));
			argsPos += AS_PTR_SIZE;
		}
		else if( parmType.IsObject() )
		{
			// Object passed by value. The script stack holds a pointer to a copy
			const asCObjectType *const ot = parmType.GetObjectType();
			void *const objPtr = *(void**)&args[argsPos];
			const asUINT parmBytes = parmType.GetSizeInMemoryBytes();
			bool freeHere = true;

			if( ot->flags & COMPLEX_MASK )
			{
				// Passed by reference to the copy. Freed by CallSystemFunction
				a.PushGP((asQWORD)objPtr, sizeof(void*));
				freeHere = false;
			}
			else if( asUINT members = GetFloatHFAMembers(parmType) )
			{
				a.PushFloatHFA((const asDWORD*)objPtr, members);
			}
			else if( (ot->flags & asOBJ_APP_FLOAT) && (parmBytes == 4 || parmBytes == 8) )
			{
				asQWORD bits = 0;
				memcpy(&bits, objPtr, parmBytes);
				a.PushFloat(bits, parmBytes);
			}
			else if( (ot->flags & asOBJ_APP_PRIMITIVE) && parmBytes <= 8 )
			{
				asQWORD value = 0;
				memcpy(&value, objPtr, parmBytes);
				a.PushGP(value, parmBytes);
			}
			else if( parmBytes > 16 )
			{
				// Large composites are passed by reference to a copy
				// The copy is freed by CallSystemFunction (AS_LARGE_OBJS_PASSED_BY_REF)
				a.PushGP((asQWORD)objPtr, sizeof(void*));
				freeHere = false;
			}
			else
			{
				a.PushComposite(objPtr, parmBytes);
			}

			if( freeHere )
			{
				// Delete the original memory
				engine->CallFree(objPtr);
			}
			argsPos += AS_PTR_SIZE;
		}
		else if( parmType.IsFloatType() )
		{
			a.PushFloat(args[argsPos], sizeof(float));
			argsPos++;
		}
		else if( parmType.IsDoubleType() )
		{
			a.PushFloat(*(asQWORD*)&args[argsPos], sizeof(double));
			argsPos += 2;
		}
		else
		{
			// Copy the value directly
			const asUINT parmDWords = parmType.GetSizeOnStackDWords();
			asUINT parmBytes = parmType.GetSizeInMemoryBytes();
			if( parmBytes == 0 || parmBytes > parmDWords * 4 ) parmBytes = parmDWords * 4;
			a.PushGP(ReadPrimitive(parmType, &args[argsPos], parmBytes), parmBytes);
			argsPos += parmDWords;
		}
	}

	if( callConv == ICC_CDECL_OBJLAST )
	{
		// Add the object pointer as the last parameter
		a.PushGP((asQWORD)obj, sizeof(void*));
	}

	if( a.overflow )
	{
		context->SetInternalException(TXT_INVALID_CALLING_CONVENTION);
		return 0;
	}

	const asQWORD numStackArgs = a.NumStackQWords();
	const asUINT  retHFAMembers = GetFloatHFAMembers(retType);

	if( retHFAMembers && !sysFunc->hostReturnInMemory )
	{
		// This is to deal with HFAs (Homogeneous Floating-point Aggregates):
		// ARM64 will place all-float composite types (of equal precision)
		// with <= 4 members in the float return registers
		asQWORD hfa[HFA_RET_REGISTERS] = {0, 0, 0, 0};
		CallARM64RetHFA(a.gpRegArgs, a.numGPRegArgs, a.floatRegArgs, a.numFloatRegArgs, a.stackArgs, numStackArgs, hfa, func);

		asDWORD packed[HFA_RET_REGISTERS] = {0, 0, 0, 0};
		for( asUINT i = 0; i < retHFAMembers; i++ )
			packed[i] = (asDWORD)hfa[i];
		memcpy(&retQW, &packed[0], sizeof(asQWORD));
		memcpy(&retQW2, &packed[2], sizeof(asQWORD));
	}
	else if( sysFunc->hostReturnFloat )
	{
		if( sysFunc->hostReturnSize == 1 )
			*(float*)&retQW = CallARM64Float(a.gpRegArgs, a.numGPRegArgs, a.floatRegArgs, a.numFloatRegArgs, a.stackArgs, numStackArgs, func);
		else
			*(double*)&retQW = CallARM64Double(a.gpRegArgs, a.numGPRegArgs, a.floatRegArgs, a.numFloatRegArgs, a.stackArgs, numStackArgs, func);
	}
	else if( sysFunc->hostReturnInMemory )
		retQW = CallARM64RetInMemory(a.gpRegArgs, a.numGPRegArgs, a.floatRegArgs, a.numFloatRegArgs, a.stackArgs, numStackArgs, retPointer, func);
	else
	{
		if( sysFunc->hostReturnSize > 2 )
			retQW = CallARM64Ret128(a.gpRegArgs, a.numGPRegArgs, a.floatRegArgs, a.numFloatRegArgs, a.stackArgs, numStackArgs, &retQW2, func);
		else
			retQW = CallARM64(a.gpRegArgs, a.numGPRegArgs, a.floatRegArgs, a.numFloatRegArgs, a.stackArgs, numStackArgs, func);
	}

	return retQW;
}

END_AS_NAMESPACE

#endif // AS_ARM64
#endif // AS_MAX_PORTABILITY

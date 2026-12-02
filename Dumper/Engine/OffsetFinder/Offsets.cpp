#include "Offsets.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <random>
#include <unordered_set>

#include "../../Architecture/IArchDecoder.h"
#include "../../Memory/IMemory.h"
#include "../../Utils/Logger.h"
#include "../../Utils/Utils.h"
#include "../Unreal/NameArray.h"
#include "../Unreal/ObjectArray.h"

#include "DecryptCallbacks.h"
#include "OffsetFinder.h"

namespace MD7::Globals
{
	uintptr_t GObjects = 0;
	uintptr_t GNames   = 0;
	FLayouts GLayouts{};
	FInGenOffsets GOffsets{};
	FInSDKOffsets GInSDKOffsets{};
}

bool FInGenOffsets::Init(std::string& OutErrorString)
{
#define kSET_UE_OFFSET(Off, Val)                                                                         \
	{                                                                                                    \
		if (this->Off == OffsetFinder::OffsetNotFound)                                                   \
		{                                                                                                \
			this->Off = Val;                                                                             \
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "{} = 0x{:X}\n", #Off, uint32_t(this->Off)); \
		}                                                                                                \
	}

#define kINIT_UE_OFFSET(Off, Required, Init, OverrideIfInvalidVal)                                                                          \
	{                                                                                                                                       \
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "Initializing {}...\n", #Off);                                                      \
                                                                                                                                            \
		if (this->Off == OffsetFinder::OffsetNotFound)                                                                                      \
		{                                                                                                                                   \
			Init;                                                                                                                           \
		}                                                                                                                                   \
                                                                                                                                            \
		if (this->Off == OffsetFinder::OffsetNotFound && OverrideIfInvalidVal >= 0)                                                         \
		{                                                                                                                                   \
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "Overriding Invalid ( {} )...\n", #Off);                                        \
			this->Off = OverrideIfInvalidVal;                                                                                               \
		}                                                                                                                                   \
                                                                                                                                            \
		if (Required && this->Off == OffsetFinder::OffsetNotFound)                                                                          \
		{                                                                                                                                   \
			OutErrorString = fmt::format("Failed to initialize required offset ( {} )", #Off);                                              \
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "{}\n", OutErrorString);                                                       \
			return false;                                                                                                                   \
		}                                                                                                                                   \
                                                                                                                                            \
		if (this->Off == OffsetFinder::OffsetNotFound)                                                                                      \
		{                                                                                                                                   \
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Warning, "Couldn't find \"{}\" but it's not required.\n", #Off, uint32_t(this->Off)); \
		}                                                                                                                                   \
		else                                                                                                                                \
		{                                                                                                                                   \
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "{} = 0x{:X}\n", #Off, uint32_t(this->Off));                                    \
		}                                                                                                                                   \
	}

	// Objects validation
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "Finding UObject.Index...\n");
		this->Init_UObject_Index();
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "UObject.Index = 0x{:X}\n", (uint32_t)this->UObject.Index);
		if (this->UObject.Index == OffsetFinder::OffsetNotFound)
		{
			OutErrorString = fmt::format("Failed to find required offset ( UObject.Index )\nMaybe ObjObjects pointer or layout is incorrect!");
			return false;
		}
	}

	kSET_UE_OFFSET(UObject.Vft, 0);
	kINIT_UE_OFFSET(UObject.Flags, true, Init_UObject_Flags(), OffsetFinder::OffsetNotFound);
	kINIT_UE_OFFSET(UObject.Class, true, Init_UObject_Class(), OffsetFinder::OffsetNotFound);
	kINIT_UE_OFFSET(UObject.Outer, true, Init_UObject_Outer(), OffsetFinder::OffsetNotFound);
	kINIT_UE_OFFSET(UObject.Name, true, Init_UObject_Name(), OffsetFinder::OffsetNotFound);

	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "(Early) Initializing FName...\n");
		this->PreInit_FName();
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "(Early) FName.CompIdx = 0x{:X}\n", (uint32_t)MD7::Globals::GOffsets.FName.CompIdx);
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "(Early) FName.Number = 0x{:X}\n", (uint32_t)MD7::Globals::GOffsets.FName.Number);
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "(Early) FName.SizeOf = 0x{:X}\n", (uint32_t)MD7::Globals::GOffsets.FName.SizeOf);
	}

	/* CastFlags is needed by Init_UStruct_Children(); find early, then re-find authoritatively after FProperty detection. */
	const int32 ProfileCastFlags = this->UClass.CastFlags;

	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "(Early) Initializing UClass.CastFlags for UStruct.Children...\n");
	if (this->UClass.CastFlags == OffsetFinder::OffsetNotFound)
	{
		Init_UClass_CastFlags();
	}

	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "(Early) UClass.CastFlags = 0x{:X}\n", uint32_t(this->UClass.CastFlags));

	kINIT_UE_OFFSET(UStruct.Children, true, Init_UStruct_Children(), OffsetFinder::OffsetNotFound);

	kINIT_UE_OFFSET(UField.Next, true, Init_UField_Next(), OffsetFinder::OffsetNotFound);

	kINIT_UE_OFFSET(UStruct.SuperStruct, true, Init_UStruct_SuperStruct(), OffsetFinder::OffsetNotFound);
	kINIT_UE_OFFSET(UStruct.Size, true, Init_UStruct_Size(), OffsetFinder::OffsetNotFound);
	kINIT_UE_OFFSET(UStruct.MinAlignment, true, Init_UStruct_MinAlignment(), OffsetFinder::OffsetNotFound);

	// The re-find exists to correct the early guess above, so it must not discard a value supplied by the profile.
	if (ProfileCastFlags == OffsetFinder::OffsetNotFound)
		this->UClass.CastFlags = OffsetFinder::OffsetNotFound;

	kINIT_UE_OFFSET(UClass.CastFlags, true, Init_UClass_CastFlags(), OffsetFinder::OffsetNotFound);

	kINIT_UE_OFFSET(UStruct.StructBaseChain, false, Init_UStruct_StructBaseChain(), OffsetFinder::OffsetNotFound);

	if (InternalSettings::bUseFProperty)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "Game uses FProperty system\n");
		kINIT_UE_OFFSET(UStruct.ChildProperties, true, Init_UStruct_ChildProperties(), OffsetFinder::OffsetNotFound);

		kSET_UE_OFFSET(FField.Vft, 0);

		kINIT_UE_OFFSET(FField.Class, true, Init_FField_Class(), OffsetFinder::OffsetNotFound);
		kINIT_UE_OFFSET(FField.Owner, true, Init_FField_Owner(), OffsetFinder::OffsetNotFound);
		kINIT_UE_OFFSET(FField.Next, true, Init_FField_Next(), OffsetFinder::OffsetNotFound);
		kINIT_UE_OFFSET(FField.Name, true, Init_FField_Name(), OffsetFinder::OffsetNotFound);
		kINIT_UE_OFFSET(FField.EditorOnlyMetadata, false, Init_FField_EditorOnlyMetaData(), OffsetFinder::OffsetNotFound);

		kINIT_UE_OFFSET(FFieldClass.CastFlags, true, Init_FFieldClass_CastFlags(), OffsetFinder::OffsetNotFound);
		kINIT_UE_OFFSET(FFieldClass.Name, true, Init_FFieldClass_Name(), OffsetFinder::OffsetNotFound);
	}

	kINIT_UE_OFFSET(UClass.ClassDefaultObject, true, Init_UClass_ClassDefaultObject(), OffsetFinder::OffsetNotFound);
	kINIT_UE_OFFSET(UClass.ImplementedInterfaces, false, Init_UClass_InitImplementedInterfaces(), OffsetFinder::OffsetNotFound);

	kINIT_UE_OFFSET(UEnum.Names, true, Init_UEnum_Names(), OffsetFinder::OffsetNotFound);
	kINIT_UE_OFFSET(UEnum.UnderlyingType, false, Init_UEnum_UnderlayingType(), OffsetFinder::OffsetNotFound);

	kINIT_UE_OFFSET(UFunction.FunctionFlags, true, Init_UFunction_FunctionFlags(), OffsetFinder::OffsetNotFound);
	kINIT_UE_OFFSET(UFunction.NumParams, false, Init_UFunction_NumParams(), OffsetFinder::OffsetNotFound);
	kINIT_UE_OFFSET(UFunction.ParamSize, false, Init_UFunction_ParamSize(), OffsetFinder::OffsetNotFound);
	kINIT_UE_OFFSET(UFunction.ExecFunction, true, Init_UFunction_ExecFunction(), OffsetFinder::OffsetNotFound);

	kINIT_UE_OFFSET(Property.ElementSize, true, Init_Property_ElementSize(), OffsetFinder::OffsetNotFound);
	kINIT_UE_OFFSET(Property.ArrayDim, true, Init_Property_ArrayDim(), OffsetFinder::OffsetNotFound);
	kINIT_UE_OFFSET(Property.Offset_Internal, true, Init_Property_OffsetInternal(), OffsetFinder::OffsetNotFound);
	kINIT_UE_OFFSET(Property.PropertyFlags, true, Init_Property_PropertyFlags(), OffsetFinder::OffsetNotFound);

	kINIT_UE_OFFSET(BoolProperty.Base, true, Init_BoolProperty_Base(), OffsetFinder::OffsetNotFound);

	kINIT_UE_OFFSET(EnumProperty.Base, true, Init_EnumProperty_Base(), BoolProperty.Base);

	kSET_UE_OFFSET(Property.SizeOf, EnumProperty.Base);

	kINIT_UE_OFFSET(ObjectProperty.PropertyClass, true, Init_ObjectProperty_PropertyClass(), Property.SizeOf);

	kINIT_UE_OFFSET(ByteProperty.Enum, false, Init_ByteProperty_Enum(), Property.SizeOf);

	kINIT_UE_OFFSET(StructProperty.Struct, true, Init_StructProperty_Struct(), Property.SizeOf);

	kINIT_UE_OFFSET(DelegateProperty.SignatureFunction, true, Init_DelegateProperty_SignatureFunction(), Property.SizeOf);

	kINIT_UE_OFFSET(ArrayProperty.Inner, true, Init_ArrayProperty_Inner(), Property.SizeOf);

	kINIT_UE_OFFSET(SetProperty.ElementProp, true, Init_SetProperty_ElementProp(), Property.SizeOf);

	kINIT_UE_OFFSET(MapProperty.Base, true, Init_MapProperty_Base(), Property.SizeOf);

	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "(Late) Initializing FName...\n");
		this->PostInit_FName();
	}

	if (InternalSettings::bUseFProperty)
	{
		kSET_UE_OFFSET(FieldPathProperty.FieldClass, Property.SizeOf);
	}

	kSET_UE_OFFSET(OptionalProperty.ValueProperty, Property.SizeOf);

	kSET_UE_OFFSET(ClassProperty.MetaClass, ObjectProperty.PropertyClass + sizeof(void*));

	kSET_UE_OFFSET(FInstancedStruct.ScriptStruct, 0x00);
	kSET_UE_OFFSET(FInstancedStruct.StructMemory, sizeof(void*));

	return true;

#undef kINIT_UE_OFFSET
}

/* UObject */
bool FInGenOffsets::Init_UObject_Flags()
{
	this->UObject.Flags = OffsetFinder::OffsetNotFound;

	constexpr auto EnumFlagValueToSearch = 0x43;

	/* We're looking for a commonly occuring flag and this number basically defines the minimum number that counts ad "commonly occuring". */
	constexpr auto MinNumFlagValuesRequiredAtOffset = 0xA0;

	for (int i = 0; i < 0x20; i++)
	{
		int Offset = 0x0;
		while (Offset != OffsetFinder::OffsetNotFound)
		{
			void* Ptr = ObjectArray::GetByIndex(i).GetAddress();

			// Look for 0x43 in this object, as it is a really common value for UObject::Flags
			Offset = OffsetFinder::FindOffset(std::vector{std::pair{Ptr, EnumFlagValueToSearch}}, Offset, OffsetFinder::DefaultMaxOffsetScan, FDecryptFn<int32>([](const FDecryptContext<int32>& Context)
			{ return static_cast<int32>(MD7::Globals::GDecryptCallbacks.UObject.Flags({.Address = Context.Address, .RawValue = static_cast<EObjectFlags>(Context.RawValue)})); }));

			if (Offset == OffsetFinder::OffsetNotFound)
				break; // Early exit

			/* We're looking for a common flag. To check if the flag  is common we're checking the first 0x100 objects to see how often the flag occures at this offset. */
			int32 NumObjectsWithFlagAtOffset = 0x0;

			int Counter = 0;
			for (UEObject Obj : ObjectArray())
			{
				// Only check the (possible) flags of the first 0x100 objects
				if (Counter++ == 0x100)
					break;

				const uintptr_t FlagsAddr      = reinterpret_cast<uintptr_t>(Obj.GetAddress()) + Offset;
				const int32 TypedValueAtOffset = static_cast<int32>(MD7::Globals::GDecryptCallbacks.UObject.Flags({.Address = FlagsAddr, .RawValue = MD7::Globals::GMemory->Read<EObjectFlags>(FlagsAddr)}));

				if (TypedValueAtOffset == EnumFlagValueToSearch)
					NumObjectsWithFlagAtOffset++;
			}

			if (NumObjectsWithFlagAtOffset > MinNumFlagValuesRequiredAtOffset)
			{
				this->UObject.Flags = Offset;
				return true;
			}
		}
	}

	return false;
}

bool FInGenOffsets::Init_UObject_Index()
{
	this->UObject.Index = OffsetFinder::OffsetNotFound;

	std::vector<std::pair<void*, int32_t>> Infos;

	Infos.emplace_back(ObjectArray::GetByIndex(0x055).GetAddress(), 0x055);
	Infos.emplace_back(ObjectArray::GetByIndex(0x123).GetAddress(), 0x123);

	this->UObject.Index = OffsetFinder::FindOffset<4>(Infos, sizeof(void*), OffsetFinder::DefaultMaxOffsetScan, MD7::Globals::GDecryptCallbacks.UObject.Index); // Skip VTable
	return this->UObject.Index != OffsetFinder::OffsetNotFound;
}

bool FInGenOffsets::Init_UObject_Class()
{
	this->UObject.Class = OffsetFinder::OffsetNotFound;

	/* Checks for a pointer that points to itself in the end. The UObject::Class pointer of "Class CoreUObject.Class" will point to "Class CoreUObject.Class". */
	auto IsValidCyclicUClassPtrOffset = [](const uint8_t* ObjA, const uint8_t* ObjB, int32_t ClassPtrOffset)
	{
		/* Will be advanced before they are used. */
		const uint8_t* NextClassA = ObjA;
		const uint8_t* NextClassB = ObjB;

		for (int MaxLoopCount = 0; MaxLoopCount < 0x10; MaxLoopCount++)
		{
			const uint8_t* CurrentClassA = NextClassA;
			const uint8_t* CurrentClassB = NextClassB;

			const uintptr_t ClassAddrA = reinterpret_cast<uintptr_t>(NextClassA) + ClassPtrOffset;
			const uintptr_t ClassAddrB = reinterpret_cast<uintptr_t>(NextClassB) + ClassPtrOffset;

			NextClassA = reinterpret_cast<const uint8_t*>(MD7::Globals::GDecryptCallbacks.UObject.Class({.Address = ClassAddrA, .RawValue = MD7::Globals::GMemory->Read<uintptr_t>(ClassAddrA)}));
			NextClassB = reinterpret_cast<const uint8_t*>(MD7::Globals::GDecryptCallbacks.UObject.Class({.Address = ClassAddrB, .RawValue = MD7::Globals::GMemory->Read<uintptr_t>(ClassAddrB)}));

			/* If this was UObject::Class it would never be invalid. The pointer would simply point to itself.*/
			if (!NextClassA || !NextClassB || !MD7::Globals::GMemory->IsAddressReadable(reinterpret_cast<uintptr_t>(NextClassA)) || !MD7::Globals::GMemory->IsAddressReadable(reinterpret_cast<uintptr_t>(NextClassB)))
				return false;

			if (CurrentClassA == NextClassA && CurrentClassB == NextClassB)
				return true;
		}

		return false;
	};

	const uint8_t* const ObjA = static_cast<const uint8_t*>(ObjectArray::GetByIndex(0x055).GetAddress());
	const uint8_t* const ObjB = static_cast<const uint8_t*>(ObjectArray::GetByIndex(0x123).GetAddress());

	int32_t Offset = 0;
	while (Offset != OffsetFinder::OffsetNotFound)
	{
		Offset = OffsetFinder::GetValidPointerOffset<true>(ObjA, ObjB, Offset + sizeof(void*), 0x50, false, MD7::Globals::GDecryptCallbacks.UObject.Class);

		if (IsValidCyclicUClassPtrOffset(ObjA, ObjB, Offset))
		{
			this->UObject.Class = Offset;
			return true;
		}
	}

	return false;
}

bool FInGenOffsets::Init_UObject_Name()
{
	this->UObject.Name = OffsetFinder::OffsetNotFound;

	if (this->UObject.Class == OffsetFinder::OffsetNotFound || this->UObject.Index == OffsetFinder::OffsetNotFound || this->UObject.Outer == OffsetFinder::OffsetNotFound || this->UObject.Flags == OffsetFinder::OffsetNotFound)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Init_UObject_Name: One or more required offsets are not set.\n");
		return false;
	}

	auto IsPotentiallyValidOffset = [this](int32 Offset) -> bool
	{
		// Make sure 0x4 aligned Offsets are neither the start, nor the middle of a pointer-member. Irrelevant for 32-bit, because the 2nd check will be 0x2 aligned then.
		return Offset != this->UObject.Class && Offset != (this->UObject.Class + int32(sizeof(void*) / 2)) && Offset != this->UObject.Outer && Offset != (this->UObject.Outer + int32(sizeof(void*) / 2)) && Offset != this->UObject.Flags && Offset != this->UObject.Index && Offset != this->UObject.Vft && Offset != (this->UObject.Vft + int32(sizeof(void*) / 2));
	};

	// A reordered build pushes Name well past the stock 0x18; one ships it at 0x48.
	constexpr int32 kNameScanEnd = 0x58;

	this->UObject.Name = OffsetFinder::FindNameOffsetForSomeClass(IsPotentiallyValidOffset, ObjectArray().begin(), ObjectArray().end(), kNameScanEnd, ObjectArray::Num());
	return this->UObject.Name != OffsetFinder::OffsetNotFound;
}

bool FInGenOffsets::Init_UObject_Outer()
{
	this->UObject.Outer = OffsetFinder::OffsetNotFound;

	if (this->UObject.Class == OffsetFinder::OffsetNotFound || this->UObject.Index == OffsetFinder::OffsetNotFound)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Init_UObject_Outer: One or more required offsets are not set.\n");
		return false;
	}

	int32_t LowestFoundOffset = 0xFFFF;

	const int32 NumObjects = ObjectArray::Num();
	if (NumObjects < 2)
		return false;

	std::mt19937 Rng(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(ObjectArray::GetByIndex(0).GetAddress())));
	const int32_t UpperBound = (NumObjects - 1 < 0x3FF) ? (NumObjects - 1) : 0x3FF;
	std::uniform_int_distribution<int32_t> Dist(0, UpperBound);

	// loop a few times in case we accidentally choose a UPackage (which doesn't have an Outer) to find Outer
	for (int i = 0; i < 0x10; i++)
	{
		int32_t Offset = 0;

		const int32_t IndexA = Dist(Rng);
		int32_t IndexB       = Dist(Rng);
		if (IndexB == IndexA)
			IndexB = (IndexA + 1) % (UpperBound + 1);

		const void* ObjA = ObjectArray::GetByIndex(IndexA).GetAddress();
		const void* ObjB = ObjectArray::GetByIndex(IndexB).GetAddress();

		while (Offset != OffsetFinder::OffsetNotFound)
		{
			Offset = OffsetFinder::GetValidPointerOffset(ObjA, ObjB, Offset + sizeof(void*), 0x50, false, MD7::Globals::GDecryptCallbacks.UObject.Outer);

			// Make sure we didn't re-find the Class offset or Index (if the Index filed is a valid pionter for some reason).
			if (Offset != this->UObject.Class && Offset != this->UObject.Index)
				break;
		}

		if (Offset != OffsetFinder::OffsetNotFound && Offset < LowestFoundOffset)
			LowestFoundOffset = Offset;
	}

	this->UObject.Outer = LowestFoundOffset == 0xFFFF ? OffsetFinder::OffsetNotFound : LowestFoundOffset;
	return this->UObject.Outer != OffsetFinder::OffsetNotFound;
}

void FInGenOffsets::PreInit_FName()
{
	this->FName.CompIdx = 0x0;

	/*
	 * Scan all objects and accumulate three raw int32 signals at fixed offsets from each FName address.
	 * No field-gap arithmetic (Outer - Name) is used; Name can be at any position in UObject.
	 *
	 * V0 = CompIdx (always at +0x00)
	 * V4 = DisplayIdx (case-pres), Number (standard), or next-UObject-field (outline-only)
	 * V8 = Number (case-pres), or next-UObject-field (standard / case-pres+outline)
	 *
	 * nEq04  : V0 == V4 → true for case-preserving (CompIdx == DisplayIdx for ~all objects)
	 * nLow04 : V4 ∈ [1,4] → high when a real Number field lives at +0x04
	 * nLow08 : V8 ∈ [1,4] → high when a real Number field lives at +0x08 (case-preserving)
	 */
	int32 NumSampled = 0;
	int32 nEq04      = 0;
	int32 nLow04     = 0;
	int32 nLow08     = 0;

	const int MaxNumObjectsConsidered = ObjectArray::Num();
	int NumObjectsConsidered          = 0;

	for (UEObject Obj : ObjectArray())
	{
		if (NumObjectsConsidered++ >= MaxNumObjectsConsidered)
			break;

		if (!Obj)
			continue;

		const uintptr_t NameAddr = reinterpret_cast<uintptr_t>(Obj.GetFName().GetAddress());

		const int32 V0 = MD7::Globals::GDecryptCallbacks.FName.CompIdx({.Address = NameAddr, .RawValue = MD7::Globals::GMemory->Read<int32>(NameAddr)});
		const int32 V4 = MD7::Globals::GMemory->Read<int32>(NameAddr + 0x4);
		const int32 V8 = MD7::Globals::GMemory->Read<int32>(NameAddr + 0x8);

		if (V0 <= 0)
			continue;

		nEq04  += (V0 == V4) ? 1 : 0;
		nLow04 += (V4 >= 1 && V4 <= 4) ? 1 : 0;
		nLow08 += (V8 >= 1 && V8 <= 4) ? 1 : 0;
		NumSampled++;
	}

	if (NumSampled == 0)
		return;

	/*
	 * Games without FNAME_OUTLINE_NUMBER have a min. percentage of 6% of all object-names for which
	 * FName::Number is in a [1...4] range. On games with FNAME_OUTLINE_NUMBER the integer at that
	 * offset is random data, landing in [1,4] about 2% (or less) of the time.
	 * The 3% threshold gives both cases a buffer zone.
	 *
	 * PostInit_FName() provides a reliable correction via reflected property ElementSize
	 * for edge cases where the object pool is too small for the statistics to be decisive.
	 */
	const bool bCasePreserving = (nEq04 > NumSampled / 2);
	const int32 Threshold      = static_cast<int32>(NumSampled * 0.03f);

	if (bCasePreserving && nLow08 > Threshold) /* WITH_CASE_PRESERVING_NAME */
	{
		InternalSettings::bUseCasePreservingName = true;

		if (this->FName.Number == OffsetFinder::OffsetNotFound)
			this->FName.Number = 0x8;
		this->FName.SizeOf = 0xC;
	}
	else if (bCasePreserving) /* WITH_CASE_PRESERVING_NAME + FNAME_OUTLINE_NUMBER */
	{
		InternalSettings::bUseCasePreservingName = true;
		InternalSettings::bUseOutlineNumberName  = true;

		if (this->FName.Number == OffsetFinder::OffsetNotFound)
			this->FName.Number = OffsetFinder::OffsetNotFound;
		this->FName.SizeOf = 0x8;
	}
	else if (nLow04 > Threshold) /* Default */
	{
		if (this->FName.Number == OffsetFinder::OffsetNotFound)
			this->FName.Number = 0x4;
		this->FName.SizeOf = 0x8;
	}
	else /* FNAME_OUTLINE_NUMBER */
	{
		InternalSettings::bUseOutlineNumberName = true;

		if (this->FName.Number == OffsetFinder::OffsetNotFound)
			this->FName.Number = OffsetFinder::OffsetNotFound;
		this->FName.SizeOf = 0x4;
	}
}

void FInGenOffsets::PostInit_FName()
{
	const UEClass PlayerStart = ObjectArray::FindClassFast("PlayerStart");

	const int32 FNameSize = PlayerStart.FindMember("PlayerStartTag").GetSize();

	/* Nothing to do for us, everything is fine! */
	if (this->FName.SizeOf == FNameSize)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "PostInit_FName: FName.SizeOf is already correct, nothing to do.\n");
		return;
	}

	const uint8* NameAddress = static_cast<const uint8*>(PlayerStart.GetFName().GetAddress());

	const int32 FNameFirstInt /* ComparisonIndex */        = MD7::Globals::GDecryptCallbacks.FName.CompIdx({.Address = reinterpret_cast<uintptr_t>(NameAddress), .RawValue = MD7::Globals::GMemory->Read<int32>(reinterpret_cast<uintptr_t>(NameAddress))});
	const int32 FNameSecondInt /* [Number/DisplayIndex] */ = MD7::Globals::GMemory->Read<int32>(reinterpret_cast<uintptr_t>(NameAddress) + 0x4);

	if (FNameSize == 0x8 && FNameFirstInt == FNameSecondInt) /* WITH_CASE_PRESERVING_NAME + FNAME_OUTLINE_NUMBER */
	{
		InternalSettings::bUseCasePreservingName = true;
		InternalSettings::bUseOutlineNumberName  = true;

		this->FName.Number = -0x1;
		this->FName.SizeOf = 0x8;
	}
	else if (FNameSize > 0x8) /* WITH_CASE_PRESERVING_NAME */
	{
		InternalSettings::bUseOutlineNumberName  = false;
		InternalSettings::bUseCasePreservingName = true;

		this->FName.Number = FNameFirstInt == FNameSecondInt ? 0x8 : 0x4;
		this->FName.SizeOf = 0xC;
	}
	else if (FNameSize == 0x4) /* FNAME_OUTLINE_NUMBER */
	{
		InternalSettings::bUseOutlineNumberName  = true;
		InternalSettings::bUseCasePreservingName = false;

		this->FName.Number = -0x1;
		this->FName.SizeOf = 0x4;
	}
	else /* Default */
	{
		InternalSettings::bUseOutlineNumberName  = false;
		InternalSettings::bUseCasePreservingName = false;

		this->FName.Number = 0x4;
		this->FName.SizeOf = 0x8;
	}

	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "(Late) FName.CompIdx = 0x{:X}\n", (uint32_t)MD7::Globals::GOffsets.FName.CompIdx);
	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "(Late) FName.Number = 0x{:X}\n", (uint32_t)MD7::Globals::GOffsets.FName.Number);
	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "(Late) FName.SizeOf = 0x{:X}\n", (uint32_t)MD7::Globals::GOffsets.FName.SizeOf);
}

bool FInGenOffsets::Init_UField_Next()
{
	this->UField.Next = OffsetFinder::OffsetNotFound;

	if (this->UObject.Index == OffsetFinder::OffsetNotFound || this->UObject.Name == OffsetFinder::OffsetNotFound ||
	    this->UObject.Flags == OffsetFinder::OffsetNotFound || this->UObject.Outer == OffsetFinder::OffsetNotFound ||
	    this->UObject.Class == OffsetFinder::OffsetNotFound)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Init_UField_Next: One or more required offsets are not set.\n");
		return false;
	}

	// Two children, so a coincidentally valid pointer has to hold for both. The pair cannot be
	// fixed: a trimmed build ships only some Kismet libraries, and an absent one skips the search.
	constexpr const char* CandidateOwners[] = {
	    "KismetSystemLibrary", "KismetStringLibrary", "KismetMathLibrary", "GameplayStatics", "PlayerController", "Controller", "Actor", "Pawn", "ActorComponent", "Object"};

	const void* ChildA = nullptr;
	const void* ChildB = nullptr;

	for (const char* OwnerName : CandidateOwners)
	{
		const void* Child = ObjectArray::FindObjectFast<UEStruct>(OwnerName).GetChild().GetAddress();
		if (!Child || Child == ChildA)
			continue;

		if (!ChildA)
			ChildA = Child;
		else
		{
			ChildB = Child;
			break;
		}
	}

	if (!ChildA || !ChildB)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Init_UField_Next: Could not resolve two classes that own a child.\n");
		return false;
	}

	const auto HighestUObjectOffset = std::max({this->UObject.Index, this->UObject.Name, this->UObject.Flags, this->UObject.Outer, this->UObject.Class});

	this->UField.Next = OffsetFinder::GetValidPointerOffset(ChildA, ChildB, Utils::Memory::AlignUp(HighestUObjectOffset + 0x4, static_cast<int>(sizeof(void*))), 0x60);
	return this->UField.Next != OffsetFinder::OffsetNotFound;
}


bool FInGenOffsets::Init_FField_Name()
{
	this->FField.Name = OffsetFinder::OffsetNotFound;

	UEFField GuidChild   = ObjectArray::FindStructFast("Guid").GetChildProperties();
	UEFField VectorChild = ObjectArray::FindStructFast("Vector").GetChildProperties();

	for (int32 Off = 0; Off < 0x40; Off += 4)
	{
		std::string GuidChildName   = GuidChild.GetName();
		std::string VectorChildName = VectorChild.GetName();

		if ((GuidChildName == "A" || GuidChildName == "D") && (VectorChildName == "X" || VectorChildName == "Z"))
		{
			this->FField.Name = Off;
			return true;
		}
	}

	auto IsPotentiallyValidOffset = [this](int32 Offset) -> bool
	{
		// Make sure 0x4 aligned Offsets are neither the start, nor the middle of a pointer-member. Irrelevant for 32-bit, because the 2nd check will be 0x2 aligned then.
		return Offset != this->FField.Class && Offset != (this->FField.Class + int32(sizeof(void*) / 2)) && Offset != this->FField.Owner && Offset != (this->FField.Owner + int32(sizeof(void*) / 2)) && Offset != this->FField.Next && Offset != (this->FField.Next + int32(sizeof(void*) / 2)) && Offset != this->FField.Vft && Offset != int32(this->FField.Vft + (sizeof(void*) / 2));
	};

	AllFFieldIterator TmpIt;

	constexpr int32 kNameScanEnd = 0x40;

	this->FField.Name = OffsetFinder::FindNameOffsetForSomeClass(IsPotentiallyValidOffset, TmpIt.begin(), TmpIt.end(), kNameScanEnd, ObjectArray::Num());
	return this->FField.Name != OffsetFinder::OffsetNotFound;
}

bool FInGenOffsets::Init_FField_Class()
{
	this->FField.Class = OffsetFinder::OffsetNotFound;

	const UEFField GuidChild   = ObjectArray::FindStructFast("Guid").GetChildProperties();
	const UEFField VectorChild = ObjectArray::FindStructFast("Vector").GetChildProperties();

	this->FField.Class = OffsetFinder::GetValidPointerOffset<false>(GuidChild.GetAddress(), VectorChild.GetAddress(), sizeof(void*), 0x30, true);
	return this->FField.Class != OffsetFinder::OffsetNotFound;
}

bool FInGenOffsets::Init_FField_Owner()
{
	this->FField.Owner = OffsetFinder::OffsetNotFound;

	if (this->FField.Class == OffsetFinder::OffsetNotFound)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Init_FField_Owner: One or more required offsets are not set.\n");
		return false;
	}

	if (!InternalSettings::bUseFProperty)
		return false;

	const UEFField GuidChild   = ObjectArray::FindStructFast("Guid").GetChildProperties();
	const UEFField VectorChild = ObjectArray::FindStructFast("Vector").GetChildProperties();
	const UEFField ColorChild  = ObjectArray::FindStructFast("Color").GetChildProperties();

	if (!GuidChild || !VectorChild || !ColorChild)
		return false;

	const uintptr_t GuidAddr   = reinterpret_cast<uintptr_t>(ObjectArray::FindStructFast("Guid").GetAddress());
	const uintptr_t VectorAddr = reinterpret_cast<uintptr_t>(ObjectArray::FindStructFast("Vector").GetAddress());
	const uintptr_t ColorAddr  = reinterpret_cast<uintptr_t>(ObjectArray::FindStructFast("Color").GetAddress());

	if (!GuidAddr || !VectorAddr || !ColorAddr)
		return false;

	for (int32 Off = static_cast<int32>(sizeof(void*)); Off <= 0x38; Off += static_cast<int32>(sizeof(void*)))
	{
		if (Off == this->FField.Class)
			continue;

		const uintptr_t ValA = MD7::Globals::GMemory->Read<uintptr_t>(reinterpret_cast<uintptr_t>(GuidChild.GetAddress()) + Off);
		const uintptr_t ValB = MD7::Globals::GMemory->Read<uintptr_t>(reinterpret_cast<uintptr_t>(VectorChild.GetAddress()) + Off);
		const uintptr_t ValC = MD7::Globals::GMemory->Read<uintptr_t>(reinterpret_cast<uintptr_t>(ColorChild.GetAddress()) + Off);

		// Old FFieldVariant { void* Container; bool bIsUObject; }: Container holds the raw UObject pointer.
		if (ValA == GuidAddr && ValB == VectorAddr && ValC == ColorAddr)
		{
			InternalSettings::bUseMaskForFieldOwner = false;
			this->FField.Owner                      = Off;
			return true;
		}

		// New FFieldVariant (UE 5.1.1+): Container = ptr | isUObject; low bit flags UObject ownership.
		// UObject pointers are pointer-aligned so bit 0 is always 0, making this test unambiguous.
		constexpr uintptr_t kIsUObjectBit = 0x1;
		if ((ValA & ~kIsUObjectBit) == GuidAddr && (ValB & ~kIsUObjectBit) == VectorAddr && (ValC & ~kIsUObjectBit) == ColorAddr)
		{
			InternalSettings::bUseMaskForFieldOwner = true;
			this->FField.Owner                      = Off;
			return true;
		}
	}

	return false;
}

bool FInGenOffsets::Init_FField_Next()
{
	this->FField.Next = OffsetFinder::OffsetNotFound;

	if (this->FField.Class == OffsetFinder::OffsetNotFound || this->FField.Owner == OffsetFinder::OffsetNotFound)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Init_FField_Next: One or more required offsets are not set.\n");
		return false;
	}

	const void* GuidChildren   = ObjectArray::FindStructFast("Guid").GetChildProperties().GetAddress();
	const void* VectorChildren = ObjectArray::FindStructFast("Vector").GetChildProperties().GetAddress();

	for (int32 Off = static_cast<int32>(sizeof(void*)); Off <= 0x48; Off += static_cast<int32>(sizeof(void*)))
	{
		// Class and Owner are also valid vtable-bearing pointers — skip both to avoid false positives.
		if (Off == this->FField.Class || Off == this->FField.Owner)
			continue;

		const uintptr_t ValA = MD7::Globals::GMemory->Read<uintptr_t>(reinterpret_cast<uintptr_t>(GuidChildren) + Off);
		const uintptr_t ValB = MD7::Globals::GMemory->Read<uintptr_t>(reinterpret_cast<uintptr_t>(VectorChildren) + Off);

		const bool bAValid = MD7::Globals::GMemory->IsAddressReadable(ValA) && MD7::Globals::GMemory->IsAddressReadable(MD7::Globals::GMemory->Read<uintptr_t>(ValA));
		const bool bBValid = MD7::Globals::GMemory->IsAddressReadable(ValB) && MD7::Globals::GMemory->IsAddressReadable(MD7::Globals::GMemory->Read<uintptr_t>(ValB));

		if (bAValid && bBValid)
		{
			this->FField.Next = Off;
			return true;
		}
	}

	return false;
}

bool FInGenOffsets::Init_FField_EditorOnlyMetaData()
{
	this->FField.EditorOnlyMetadata = OffsetFinder::OffsetNotFound;

	const UEFField GuidChild1 = ObjectArray::FindStructFast("Guid").GetChildProperties();
	const UEFField GuidChild2 = GuidChild1.GetNext();

	auto IsPotentiallyValidOffset = [this](int32 Offset) -> bool
	{
		// Make sure 0x4 aligned Offsets are neither the start, nor the middle of a pointer-member. Irrelevant for 32-bit, because the 2nd check will be 0x2 aligned then.
		return Offset != this->FField.Class && Offset != (this->FField.Class + int32(sizeof(void*) / 2)) && Offset != this->FField.Owner && Offset != (this->FField.Owner + int32(sizeof(void*) / 2)) && Offset != this->FField.Next && Offset != (this->FField.Next + int32(sizeof(void*) / 2)) && Offset != this->FField.Vft && Offset != (this->FField.Vft + int32(sizeof(void*) / 2)) && Offset != this->FField.Name && Offset != (this->FField.Name + this->FName.SizeOf);
	};

	int32 StartingOffset = 0x8;

	// Only pay attention to the 0x8 aligned size-options of FName, since the pair in the TMap is 0x8 aligned because of FString
	struct alignas(0x4) Name08Byte
	{
		uint8 Pad[0x08];
	};
	struct alignas(0x4) Name16Byte
	{
		uint8 Pad[0x10];
	};

	static auto AreValidMetadataMaps = []<typename NameType>(uintptr_t Addr1, uintptr_t Addr2) -> bool
	{
		TMap<NameType, FString> Map1 = MD7::Globals::GMemory->Read<TMap<NameType, FString>>(Addr1);
		TMap<NameType, FString> Map2 = MD7::Globals::GMemory->Read<TMap<NameType, FString>>(Addr2);

		if (!Map1.IsValid() || !Map2.IsValid())
			return false;

		auto GetFirstFString = [](const TMap<NameType, FString>& Map) -> FString
		{
			for (int32 i = 0; i < Map.NumAllocated(); i++)
			{
				if (!Map.GetAllocationFlags()[i])
					continue;
				return MD7::Globals::GMemory->Read<FString>(Map.GetElementAddress(i) + sizeof(NameType));
			}
			return {};
		};

		return GetFirstFString(Map1).IsValid() && GetFirstFString(Map2).IsValid();
	};

	while (true)
	{
		if (!IsPotentiallyValidOffset(StartingOffset))
		{
			StartingOffset += sizeof(void*);
			continue;
		}

		const int32 Offset = OffsetFinder::GetValidPointerOffset<false>(GuidChild1.GetAddress(), GuidChild2.GetAddress(), StartingOffset, 0x40);
		StartingOffset     = Offset + sizeof(void*);

		if (Offset == OffsetFinder::OffsetNotFound)
			break;

		if (!IsPotentiallyValidOffset(Offset))
			continue;

		const uintptr_t RemoteAddr1 = MD7::Globals::GMemory->Read<uintptr_t>(reinterpret_cast<uintptr_t>(GuidChild1.GetAddress()) + Offset);
		const uintptr_t RemoteAddr2 = MD7::Globals::GMemory->Read<uintptr_t>(reinterpret_cast<uintptr_t>(GuidChild2.GetAddress()) + Offset);

		if (!RemoteAddr1 || !RemoteAddr2 || !MD7::Globals::GMemory->IsAddressReadable(RemoteAddr1) || !MD7::Globals::GMemory->IsAddressReadable(RemoteAddr2))
			continue;

		// Read as Name08Byte for structural validity checks (TMap header layout is NameType-independent)
		TMap<Name08Byte, FString> LocalMap1 = MD7::Globals::GMemory->Read<TMap<Name08Byte, FString>>(RemoteAddr1);
		TMap<Name08Byte, FString> LocalMap2 = MD7::Globals::GMemory->Read<TMap<Name08Byte, FString>>(RemoteAddr2);

		if (!LocalMap1.IsValid() || !LocalMap2.IsValid())
			continue;

		if (LocalMap1.Num() <= 0 || LocalMap2.Num() <= 0)
			continue;

		if (LocalMap1.Num() >= 0x10 || LocalMap2.Num() >= 0x10)
			continue;

		auto GetDataPtrOfArrayInMap = [](const auto& Map) -> const void*
		{
			// TMap's backing TArray sits at offset 0x0, so the first pointer in the map is
			// that TArray's Data member.
			return *reinterpret_cast<const void* const*>(&Map);
		};

		if (!MD7::Globals::GMemory->IsAddressReadable(reinterpret_cast<uintptr_t>(GetDataPtrOfArrayInMap(LocalMap1))) || !MD7::Globals::GMemory->IsAddressReadable(reinterpret_cast<uintptr_t>(GetDataPtrOfArrayInMap(LocalMap2))))
			continue;

		if (this->FName.SizeOf <= 0x8)
		{
			if (AreValidMetadataMaps.template operator()<Name08Byte>(RemoteAddr1, RemoteAddr2))
			{
				this->FField.EditorOnlyMetadata = Offset;
				return true;
			}
		}
		else
		{
			if (AreValidMetadataMaps.template operator()<Name16Byte>(RemoteAddr1, RemoteAddr2))
			{
				this->FField.EditorOnlyMetadata = Offset;
				return true;
			}
		}
	}

	return false;
}

bool FInGenOffsets::Init_FFieldClass_CastFlags()
{
	this->FFieldClass.CastFlags = OffsetFinder::OffsetNotFound;

	std::vector<std::pair<void*, EClassCastFlags>> Infos;

	const UEFField GuidChild   = ObjectArray::FindStructFast("Guid").GetChildProperties();
	const UEFField ColourChild = ObjectArray::FindStructFast("Color").GetChildProperties();

	Infos.push_back({GuidChild.GetClass().GetAddress(), EClassCastFlags::Field | EClassCastFlags::Property | EClassCastFlags::NumericProperty | EClassCastFlags::IntProperty});
	Infos.push_back({ColourChild.GetClass().GetAddress(), EClassCastFlags::Field | EClassCastFlags::Property | EClassCastFlags::NumericProperty | EClassCastFlags::ByteProperty});

	this->FFieldClass.CastFlags = OffsetFinder::FindOffset(Infos, sizeof(void*), 0x30);
	return this->FFieldClass.CastFlags != OffsetFinder::OffsetNotFound;
}

bool FInGenOffsets::Init_FFieldClass_Name()
{
	this->FFieldClass.Name = OffsetFinder::OffsetNotFound;

	std::vector<uintptr_t> Classes;
	auto TryAdd = [&](const char* StructName)
	{
		const UEFField Child = ObjectArray::FindStructFast(StructName).GetChildProperties();
		if (!Child)
			return;
		const void* Addr = Child.GetClass().GetAddress();
		if (Addr && MD7::Globals::GMemory->IsAddressReadable(reinterpret_cast<uintptr_t>(Addr)))
			Classes.push_back(reinterpret_cast<uintptr_t>(Addr));
	};

	TryAdd("Guid");
	TryAdd("Vector");
	TryAdd("Color");

	if (Classes.empty())
		return false;

	/*
	 * A name read at the wrong offset is not necessarily unreadable. With an FNamePool any small
	 * positive value indexes *somewhere* inside a block and decodes to a string, and the upper half
	 * of a 64-bit pointer is exactly such a value whenever the image is mapped above 4GB -- there it
	 * reads as 1. Index 1 lands one stride into the first entry and yields a run-on string that
	 * still contains "Property" as a substring, so a substring test alone happily accepts the upper
	 * half of whatever pointer precedes the real FName, four bytes short of the truth.
	 *
	 * Two properties separate the real offset from that near-miss:
	 *   - every FFieldClass reachable from a property is named "<Something>Property", a bare
	 *     identifier, so the name has to *end* with "Property" and consist only of identifier
	 *     characters -- a mid-entry decode runs two names together and carries the separator; and
	 *   - the seeds are deliberately different property types (Guid's first member is an integer,
	 *     Vector's a floating-point one, Color's a byte), so they cannot all share a single name.
	 *     A constant read out of a pointer half gives every seed the same index, hence one name.
	 */
	auto IsFieldClassName = [](const std::string& Name) -> bool
	{
		if (!Name.ends_with("Property"))
			return false;

		return std::all_of(Name.begin(), Name.end(), [](unsigned char Char)
		{ return std::isalnum(Char) || Char == '_'; });
	};

	auto FindNameOffset = [&](bool bStrict) -> int32
	{
		for (int32 Off = 0x00; Off <= int32(sizeof(void*) * 5); Off += 0x04)
		{
			std::vector<std::string> Names;
			Names.reserve(Classes.size());

			for (const uintptr_t& Entry : Classes)
			{
				const int32 CmpIdx = MD7::Globals::GMemory->Read<int32>(Entry + Off);
				if (CmpIdx <= 0)
					break;

				std::string Name = NameArray::GetNameEntry(CmpIdx).GetString();

				if (!(bStrict ? IsFieldClassName(Name) : (Name.size() >= 5 && Name.find("Property") != std::string::npos)))
					break;

				Names.push_back(std::move(Name));
			}

			if (Names.size() != Classes.size())
				continue;

			if (bStrict && Names.size() > 1 && std::equal(Names.begin() + 1, Names.end(), Names.begin()))
				continue;

			return Off;
		}

		return OffsetFinder::OffsetNotFound;
	};

	this->FFieldClass.Name = FindNameOffset(true);

	/*
	 * This offset is required, so the stricter test must never turn a dump that used to complete
	 * into a hard failure: fall back to the original loose match, and say that the result is only
	 * as trustworthy as that match.
	 */
	if (this->FFieldClass.Name == OffsetFinder::OffsetNotFound)
	{
		this->FFieldClass.Name = FindNameOffset(false);

		if (this->FFieldClass.Name != OffsetFinder::OffsetNotFound)
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Warning, "Init_FFieldClass_Name: no offset passed validation; falling back to 0x{:X} on a loose name match. Property class names may be wrong.\n", (uint32_t)this->FFieldClass.Name);
	}

	return this->FFieldClass.Name != OffsetFinder::OffsetNotFound;
}


// This function assumes that the EnumObj passed in is valid and that the values of the enum are starting at 0
void InializeUEnumSettings(const void* EnumObj, const uint32_t UEnumNumValuesOffset)
{
	constexpr uintptr_t UE5EnumDynamicAllocationTag = 0x1;

	{
		// On UE5.6+ there are two arrays, one for just the FName*/UTF8Char* and one for just int64* values. Check if the array before NumValues contains just Values or TPair<Name, Value>.
		const uintptr_t PossibleValueArrayTaggedPtr = MD7::Globals::GMemory->Read<uintptr_t>(reinterpret_cast<uintptr_t>(EnumObj) + UEnumNumValuesOffset - sizeof(void*));
		const uintptr_t PossibleValueArrayAddr      = PossibleValueArrayTaggedPtr & ~UE5EnumDynamicAllocationTag;

		if (MD7::Globals::GMemory->IsAddressReadable(PossibleValueArrayAddr) && MD7::Globals::GMemory->IsAddressReadable(PossibleValueArrayAddr + sizeof(int64)) && MD7::Globals::GMemory->IsAddressReadable(PossibleValueArrayAddr + 2 * sizeof(int64)))
		{
			if (MD7::Globals::GMemory->Read<int64>(PossibleValueArrayAddr) == 0 && MD7::Globals::GMemory->Read<int64>(PossibleValueArrayAddr + sizeof(int64)) == 1 && MD7::Globals::GMemory->Read<int64>(PossibleValueArrayAddr + 2 * sizeof(int64)) == 2)
			{
				InternalSettings::bIsNewUE5EnumNamesContainer = true;
				return;
			}
		}
	}

	using ValueType = int64;
	struct Name08Byte
	{
		uint8 Pad[0x8];
	};
	struct Name16Byte
	{
		uint8 Pad[0x10];
	};

	const uint8* ArrayAddress = static_cast<const uint8*>(EnumObj) + UEnumNumValuesOffset - sizeof(void*);

	auto InitEnumSettings = []<typename NameType>(const TArray<TPair<NameType, ValueType>>& ArrayOfNameValuePairs)
	{
		if (ArrayOfNameValuePairs[1].Second == 1 && ArrayOfNameValuePairs[2].Second == 2)
			return;

		// Fallback: the full-width value read didn't look like a sequential index, so check
		// whether only the low byte of that same slot holds one (the rare pre-UE4.15-era
		// byte-sized enum value packed into an otherwise wider slot).
		if (static_cast<uint8_t>(ArrayOfNameValuePairs[1].Second) == 1 && static_cast<uint8_t>(ArrayOfNameValuePairs[2].Second) == 2)
		{
			InternalSettings::bIsSmallEnumValue = true;
			return;
		}

		InternalSettings::bIsEnumNameOnly = true;
	};

	if (InternalSettings::bUseCasePreservingName)
	{
		InitEnumSettings(MD7::Globals::GMemory->Read<TArray<TPair<Name16Byte, ValueType>>>(reinterpret_cast<uintptr_t>(ArrayAddress)));
	}
	else
	{
		InitEnumSettings(MD7::Globals::GMemory->Read<TArray<TPair<Name08Byte, ValueType>>>(reinterpret_cast<uintptr_t>(ArrayAddress)));
	}
}

bool FInGenOffsets::Init_UEnum_Names()
{
	this->UEnum.Names = OffsetFinder::OffsetNotFound;

	std::vector<std::pair<void*, int32_t>> Infos;

	Infos.push_back({ObjectArray::FindObjectFast("ENetRole", EClassCastFlags::Enum).GetAddress(), 0x5});
	Infos.push_back({ObjectArray::FindObjectFast("ETraceTypeQuery", EClassCastFlags::Enum).GetAddress(), 0x22});

	int UEnumNumValuesOffset = OffsetFinder::FindOffset(Infos, OffsetFinder::DefaultUObjectSize, OffsetFinder::DefaultMaxOffsetScan);

	if (UEnumNumValuesOffset == OffsetFinder::OffsetNotFound)
	{
		Infos[0] = {ObjectArray::FindObjectFast("EAlphaBlendOption", EClassCastFlags::Enum).GetAddress(), 0x10};
		Infos[1] = {ObjectArray::FindObjectFast("EUpdateRateShiftBucket", EClassCastFlags::Enum).GetAddress(), 0x8};

		UEnumNumValuesOffset = OffsetFinder::FindOffset(Infos, OffsetFinder::DefaultUObjectSize, OffsetFinder::DefaultMaxOffsetScan);
	}

	if (UEnumNumValuesOffset == OffsetFinder::OffsetNotFound)
		return false;

	InializeUEnumSettings(Infos[0].first, UEnumNumValuesOffset);

	this->UEnum.Names = UEnumNumValuesOffset - static_cast<int32>(sizeof(void*));
	return true;
}

bool FInGenOffsets::Init_UEnum_UnderlayingType()
{
	this->UEnum.UnderlyingType = OffsetFinder::OffsetNotFound;

	std::vector<std::pair<void*, UEEnum::EUnderlyingType>> Infos;
	Infos.push_back({ObjectArray::FindObjectFast("ENetRole", EClassCastFlags::Enum).GetAddress(), UEEnum::EUnderlyingType::uint8});
	Infos.push_back({ObjectArray::FindObjectFast("ETraceTypeQuery", EClassCastFlags::Enum).GetAddress(), UEEnum::EUnderlyingType::uint8});

	int UEnumUnderlayingTypeOffset = OffsetFinder::FindOffset(Infos, OffsetFinder::DefaultUObjectSize, 0xA0);

	if (UEnumUnderlayingTypeOffset == OffsetFinder::OffsetNotFound)
	{
		Infos[0] = {ObjectArray::FindObjectFast("EAlphaBlendOption", EClassCastFlags::Enum).GetAddress(), UEEnum::EUnderlyingType::uint8};
		Infos[1] = {ObjectArray::FindObjectFast("EUpdateRateShiftBucket", EClassCastFlags::Enum).GetAddress(), UEEnum::EUnderlyingType::uint8};

		UEnumUnderlayingTypeOffset = OffsetFinder::FindOffset(Infos, OffsetFinder::DefaultUObjectSize, 0xA0);
	}

	InternalSettings::bHasUnderlayingTypeInUEnum = UEnumUnderlayingTypeOffset != OffsetFinder::OffsetNotFound;

	this->UEnum.UnderlyingType = UEnumUnderlayingTypeOffset;
	return this->UEnum.UnderlyingType != OffsetFinder::OffsetNotFound;
}

bool FInGenOffsets::Init_UStruct_SuperStruct()
{
	this->UStruct.SuperStruct = OffsetFinder::OffsetNotFound;

	std::vector<std::pair<void*, void*>> Infos;

	Infos.push_back({ObjectArray::FindObjectFast("Struct").GetAddress(), ObjectArray::FindObjectFast("Field").GetAddress()});
	Infos.push_back({ObjectArray::FindObjectFast("Class").GetAddress(), ObjectArray::FindObjectFast("Struct").GetAddress()});

	// Thanks to the ue4 dev who decided UStruct should be spelled Ustruct
	if (Infos[0].first == nullptr)
		Infos[0].first = Infos[1].second = ObjectArray::FindObjectFast("struct").GetAddress();

	this->UStruct.SuperStruct = OffsetFinder::FindOffset(Infos, OffsetFinder::DefaultUObjectSize, OffsetFinder::DefaultMaxOffsetScan);
	return this->UStruct.SuperStruct != OffsetFinder::OffsetNotFound;
}

bool FInGenOffsets::Init_UStruct_Children()
{
	this->UStruct.Children = OffsetFinder::OffsetNotFound;

	std::vector<std::pair<void*, void*>> Infos;

	if (ObjectArray::FindObject("ObjectProperty Engine.Controller.TransformComponent", EClassCastFlags::ObjectProperty))
	{
		Infos.push_back({ObjectArray::FindObjectFast("Vector").GetAddress(), ObjectArray::FindObjectFastInOuter("X", "Vector").GetAddress()});
		Infos.push_back({ObjectArray::FindObjectFast("Vector4").GetAddress(), ObjectArray::FindObjectFastInOuter("X", "Vector4").GetAddress()});
		Infos.push_back({ObjectArray::FindObjectFast("Vector2D").GetAddress(), ObjectArray::FindObjectFastInOuter("X", "Vector2D").GetAddress()});
		Infos.push_back({ObjectArray::FindObjectFast("Guid").GetAddress(), ObjectArray::FindObjectFastInOuter("A", "Guid").GetAddress()});

		this->UStruct.Children = OffsetFinder::FindOffset(Infos, 0x14, OffsetFinder::DefaultMaxOffsetScan);
		return this->UStruct.Children != OffsetFinder::OffsetNotFound;
	}

	Infos.push_back({ObjectArray::FindObjectFast("PlayerController").GetAddress(), ObjectArray::FindObjectFastInOuter("WasInputKeyJustReleased", "PlayerController").GetAddress()});
	Infos.push_back({ObjectArray::FindObjectFast("Controller").GetAddress(), ObjectArray::FindObjectFastInOuter("UnPossess", "Controller").GetAddress()});

	InternalSettings::bUseFProperty = true;

	this->UStruct.Children = OffsetFinder::FindOffset(Infos, OffsetFinder::DefaultUObjectSize, OffsetFinder::DefaultMaxOffsetScan);
	return this->UStruct.Children != OffsetFinder::OffsetNotFound;
}

bool FInGenOffsets::Init_UStruct_ChildProperties()
{
	this->UStruct.ChildProperties = OffsetFinder::OffsetNotFound;

	const void* ObjA = ObjectArray::FindStructFast("Color").GetAddress();
	const void* ObjB = ObjectArray::FindStructFast("Guid").GetAddress();

	const int32 PtrSize = static_cast<int32>(sizeof(void*));

	auto IsUObject = [this](uintptr_t Val) -> bool
	{
		const uintptr_t IdxAddr = Val + this->UObject.Index;
		const int32 Idx         = MD7::Globals::GDecryptCallbacks.UObject.Index({.Address = IdxAddr, .RawValue = MD7::Globals::GMemory->Read<int32>(IdxAddr)});
		if (Idx < 0 || Idx >= ObjectArray::Num())
			return false;
		return ObjectArray::GetByIndex(Idx).GetAddress() == reinterpret_cast<void*>(Val);
	};

	/*
	 * UStruct inherits from UField, so ChildProperties cannot precede either base's fields. That
	 * matters beyond tidiness: an encrypted field spans several words, and a ciphertext word reads
	 * as a plausible pointer often enough to win the scan on some runs and not others.
	 */
	const auto HighestBaseOffset = std::max({this->UObject.Index, this->UObject.Name, this->UObject.Flags, this->UObject.Outer, this->UObject.Class, this->UField.Next});
	if (HighestBaseOffset == OffsetFinder::OffsetNotFound)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Init_UStruct_ChildProperties: UObject/UField offsets are not set.\n");
		return false;
	}

	const int32 MinOffset = Utils::Memory::AlignUp(HighestBaseOffset + 0x4, PtrSize);

	for (int32 Off = MinOffset; Off <= 0x80; Off += PtrSize)
	{
		const uintptr_t ValA = MD7::Globals::GMemory->Read<uintptr_t>(reinterpret_cast<uintptr_t>(ObjA) + Off);
		const uintptr_t ValB = MD7::Globals::GMemory->Read<uintptr_t>(reinterpret_cast<uintptr_t>(ObjB) + Off);

		if (!MD7::Globals::GMemory->IsAddressReadable(ValA) || !MD7::Globals::GMemory->IsAddressReadable(ValB))
			continue;

		if (IsUObject(ValA) || IsUObject(ValB))
			continue;

		const uintptr_t DerefA = MD7::Globals::GMemory->Read<uintptr_t>(ValA);
		const uintptr_t DerefB = MD7::Globals::GMemory->Read<uintptr_t>(ValB);

		if (!MD7::Globals::GMemory->IsAddressReadable(DerefA) || !MD7::Globals::GMemory->IsAddressReadable(DerefB))
			continue;

		// FStructBaseChain::StructBaseChainArray is self-referential:
		// StructBaseChainArray[0]->StructBaseChainArray == StructBaseChainArray.
		// An FField* has a vtable at offset 0 whose first entry is a function pointer, not the FField itself.
		if (MD7::Globals::GMemory->Read<uintptr_t>(DerefA) == ValA || MD7::Globals::GMemory->Read<uintptr_t>(DerefB) == ValB)
			continue;

		this->UStruct.ChildProperties = Off;
		return true;
	}

	return false;
}

bool FInGenOffsets::Init_UStruct_Size()
{
	this->UStruct.Size = OffsetFinder::OffsetNotFound;

	std::vector<std::pair<void*, int32_t>> Infos;

	Infos.push_back({ObjectArray::FindObjectFast("Color").GetAddress(), 0x04});
	Infos.push_back({ObjectArray::FindObjectFast("Guid").GetAddress(), 0x10});

	this->UStruct.Size = OffsetFinder::FindOffset(Infos, OffsetFinder::DefaultUObjectSize, OffsetFinder::DefaultMaxOffsetScan);
	return this->UStruct.Size != OffsetFinder::OffsetNotFound;
}

bool FInGenOffsets::Init_UStruct_MinAlignment()
{
	this->UStruct.MinAlignment = OffsetFinder::OffsetNotFound;

	// UStruct.Size is already resolved (Init_UStruct_Size runs first), so bound the search to
	// UStruct's own byte range - UField's end to UStruct's end - instead of a wide blind range.
	// Doesn't assume any fixed field ordering, so it holds even if a game reorders fields.
	UEStruct Struct = ObjectArray::FindStructFast("Struct");
	if (!Struct)
		Struct = ObjectArray::FindStructFast("struct");

	if (!Struct || !Struct.GetSuper())
		return false;

	const int32 UStructStart = Struct.GetSuper().GetStructSize();
	const int32 UStructEnd   = Struct.GetStructSize();

	std::vector<std::pair<void*, int16_t>> Infos;
	Infos.push_back({ObjectArray::FindObjectFast("Transform").GetAddress(), 0x10});
	Infos.push_back({ObjectArray::FindObjectFast("Quat").GetAddress(), 0x10});
	Infos.push_back({ObjectArray::FindObjectFast("InterpCurveLinearColor").GetAddress(), sizeof(void*)});
	Infos.push_back({ObjectArray::FindObjectFast("InterpCurveQuat").GetAddress(), sizeof(void*)});
	Infos.push_back({ObjectArray::FindObjectFast("Matrix").GetAddress(), 0x10});

	int32 Score = 0, TotalConsidered = 0;
	this->UStruct.MinAlignment = OffsetFinder::FindOffsetByScore(Infos, UStructStart, UStructEnd, &Score, &TotalConsidered, {this->UStruct.Size});

	if (this->UStruct.MinAlignment != OffsetFinder::OffsetNotFound && Score < TotalConsidered)
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Warning, "Init_UStruct_MinAlignment: Only {}/{} reference entries agreed at 0x{:X}\n", Score, TotalConsidered, this->UStruct.MinAlignment);

	return this->UStruct.MinAlignment != OffsetFinder::OffsetNotFound;
}

bool FInGenOffsets::Init_UStruct_StructBaseChain()
{
	this->UStruct.StructBaseChain = OffsetFinder::OffsetNotFound;

	/* FStructBaseChain was added in UE4.22. */
	UEStruct Struct = ObjectArray::FindStructFast("Struct");
	if (!Struct)
		Struct = ObjectArray::FindStructFast("struct");

	if (!Struct || !Struct.GetSuper())
		return false;

	const int32 UStructStart = Struct.GetSuper().GetStructSize();
	const int32 UStructEnd   = Struct.GetStructSize();

	auto CountSuperClasses = [](const UEStruct InStruct) -> int32
	{
		int32 Count = 0;

		UEStruct CurrentSuper = InStruct.GetSuper();
		while (CurrentSuper)
		{
			Count++;
			CurrentSuper = CurrentSuper.GetSuper();
		}

		return Count;
	};

	std::vector<std::pair<void*, int32_t>> Infos;

	UEStruct APlayerController = ObjectArray::FindClassFast("PlayerController");
	UEStruct AActor            = ObjectArray::FindClassFast("Actor");

	Infos.push_back({Struct.GetAddress(), CountSuperClasses(Struct)});
	Infos.push_back({APlayerController.GetAddress(), CountSuperClasses(APlayerController)});
	Infos.push_back({AActor.GetAddress(), CountSuperClasses(AActor)});

	constexpr auto FStructBaseChainSize = Utils::Memory::AlignUp(sizeof(void*) + sizeof(int32_t), alignof(void*));

	// FStructBaseChain::NumStructBasesInChainMinusOne is at offset sizeof(void*), after StructBaseChainArray
	const int32 CountOffset = OffsetFinder::FindOffset<sizeof(void*)>(Infos, UStructStart, UStructEnd - FStructBaseChainSize);
	if (CountOffset == OffsetFinder::OffsetNotFound)
		return false;

	this->UStruct.StructBaseChain = CountOffset - static_cast<int32>(sizeof(void*));
	return this->UStruct.StructBaseChain != OffsetFinder::OffsetNotFound;
}

bool FInGenOffsets::Init_UFunction_FunctionFlags()
{
	this->UFunction.FunctionFlags = OffsetFinder::OffsetNotFound;

	std::vector<std::pair<void*, EFunctionFlags>> Infos;

	UEStruct(ObjectArray::FindObjectFast("WasInputKeyJustPressed", EClassCastFlags::Function).GetAddress()).GetStructSize();

	Infos.push_back({ObjectArray::FindObjectFast("WasInputKeyJustPressed", EClassCastFlags::Function).GetAddress(), EFunctionFlags::Final | EFunctionFlags::Native | EFunctionFlags::Public | EFunctionFlags::BlueprintCallable | EFunctionFlags::BlueprintPure | EFunctionFlags::Const});
	Infos.push_back({ObjectArray::FindObjectFast("ToggleSpeaking", EClassCastFlags::Function).GetAddress(), EFunctionFlags::Exec | EFunctionFlags::Native | EFunctionFlags::Public});
	Infos.push_back({ObjectArray::FindObjectFast("SwitchLevel", EClassCastFlags::Function).GetAddress(), EFunctionFlags::Exec | EFunctionFlags::Native | EFunctionFlags::Public});

	// Some games don't have APlayerController::SwitchLevel(), so we replace it with APlayerController::FOV() which has the same FunctionFlags
	if (Infos[2].first == nullptr)
		Infos[2].first = ObjectArray::FindObjectFast("FOV", EClassCastFlags::Function).GetAddress();

	int32 Ret = OffsetFinder::FindOffset(Infos, OffsetFinder::DefaultUObjectSize, OffsetFinder::DefaultMaxOffsetScan);

	if (Ret == OffsetFinder::OffsetNotFound)
	{
		for (auto& [_, Flags] : Infos)
			Flags |= EFunctionFlags::RequiredAPI;

		Ret = OffsetFinder::FindOffset(Infos, OffsetFinder::DefaultUObjectSize, OffsetFinder::DefaultMaxOffsetScan);
	}

	this->UFunction.FunctionFlags = Ret;
	return this->UFunction.FunctionFlags != OffsetFinder::OffsetNotFound;
}

bool FInGenOffsets::Init_UFunction_NumParams()
{
	this->UFunction.NumParams = OffsetFinder::OffsetNotFound;

	std::vector<std::pair<void*, uint8>> Infos;

	Infos.push_back({ObjectArray::FindObjectFast("WasInputKeyJustPressed", EClassCastFlags::Function).GetAddress(), 2});
	Infos.push_back({ObjectArray::FindObjectFast("ToggleSpeaking", EClassCastFlags::Function).GetAddress(), 1});
	Infos.push_back({ObjectArray::FindObjectFast("SwitchLevel", EClassCastFlags::Function).GetAddress(), 1});

	// Some games don't have APlayerController::SwitchLevel(), so we replace it with APlayerController::FOV() which has the same FunctionFlags
	if (Infos[2].first == nullptr)
		Infos[2] = {ObjectArray::FindObjectFast("FOV", EClassCastFlags::Function).GetAddress(), 1};

	this->UFunction.NumParams = OffsetFinder::FindOffset<1>(Infos, OffsetFinder::DefaultUObjectSize, OffsetFinder::DefaultMaxOffsetScan);

	return this->UFunction.NumParams != OffsetFinder::OffsetNotFound;
}

bool FInGenOffsets::Init_UFunction_ParamSize()
{
	this->UFunction.ParamSize = OffsetFinder::OffsetNotFound;

	std::vector<std::pair<void*, uint16>> Infos;

	Infos.push_back({ObjectArray::FindObjectFast("WasInputKeyJustPressed", EClassCastFlags::Function).GetAddress(), 1 + ObjectArray::FindStructFast("Key").GetStructSize()});
	Infos.push_back({ObjectArray::FindObjectFast("ToggleSpeaking", EClassCastFlags::Function).GetAddress(), 1});
	Infos.push_back({ObjectArray::FindObjectFast("SwitchLevel", EClassCastFlags::Function).GetAddress(), sizeof(FString)});

	// Some games don't have APlayerController::SwitchLevel(), so we replace it with APlayerController::FOV() which has the same FunctionFlags
	if (Infos[2].first == nullptr)
		Infos[2] = {ObjectArray::FindObjectFast("FOV", EClassCastFlags::Function).GetAddress(), 4};

	this->UFunction.ParamSize = OffsetFinder::FindOffset<2>(Infos, OffsetFinder::DefaultUObjectSize, OffsetFinder::DefaultMaxOffsetScan);

	return this->UFunction.ParamSize != OffsetFinder::OffsetNotFound;
}

bool FInGenOffsets::Init_UFunction_ExecFunction()
{
	this->UFunction.ExecFunction = OffsetFinder::OffsetNotFound;

	std::vector<std::pair<void*, EFunctionFlags>> Infos;

	uintptr_t WasInputKeyJustPressed = reinterpret_cast<uintptr_t>(ObjectArray::FindObjectFast("WasInputKeyJustPressed", EClassCastFlags::Function).GetAddress());
	uintptr_t ToggleSpeaking         = reinterpret_cast<uintptr_t>(ObjectArray::FindObjectFast("ToggleSpeaking", EClassCastFlags::Function).GetAddress());
	uintptr_t SwitchLevel_Or_FOV     = reinterpret_cast<uintptr_t>(ObjectArray::FindObjectFast("SwitchLevel", EClassCastFlags::Function).GetAddress());

	// Some games don't have APlayerController::SwitchLevel(), so we replace it with APlayerController::FOV() which has the same FunctionFlags
	if (SwitchLevel_Or_FOV == 0)
		SwitchLevel_Or_FOV = reinterpret_cast<uintptr_t>(ObjectArray::FindObjectFast("FOV", EClassCastFlags::Function).GetAddress());

	UEStruct Struct = ObjectArray::FindStructFast("Struct");
	if (!Struct)
		Struct = ObjectArray::FindStructFast("struct");

	if (!Struct)
		return false;

	const int32 UFunctionStart = Struct.GetStructSize();

	const ModuleInfo ModInfo = MD7::Globals::GMemory->GetUnrealModule();
	for (int i = UFunctionStart; i < 0x140; i += sizeof(void*))
	{
		uintptr_t A = MD7::Globals::GMemory->Read<uintptr_t>(WasInputKeyJustPressed + i);
		uintptr_t B = MD7::Globals::GMemory->Read<uintptr_t>(ToggleSpeaking + i);
		uintptr_t C = MD7::Globals::GMemory->Read<uintptr_t>(SwitchLevel_Or_FOV + i);

		if (ModInfo.Contains(A) && ModInfo.Contains(B) && ModInfo.Contains(C))
		{
			this->UFunction.ExecFunction = i;
			return true;
		}
	}

	return false;
}

bool FInGenOffsets::Init_UClass_CastFlags()
{
	this->UClass.CastFlags = OffsetFinder::OffsetNotFound;

	std::vector<std::pair<void*, EClassCastFlags>> Infos;

	Infos.push_back({ObjectArray::FindObjectFast("Actor").GetAddress(), EClassCastFlags::Actor});
	Infos.push_back({ObjectArray::FindObjectFast("Class").GetAddress(), EClassCastFlags::Field | EClassCastFlags::Struct | EClassCastFlags::Class});

	constexpr int32 kCastFlagsMaxOffset = 0x280;

	this->UClass.CastFlags = OffsetFinder::FindOffset(Infos, OffsetFinder::DefaultUObjectSize, kCastFlagsMaxOffset);
	return this->UClass.CastFlags != OffsetFinder::OffsetNotFound;
}

bool FInGenOffsets::Init_UClass_ClassDefaultObject()
{
	this->UClass.ClassDefaultObject = OffsetFinder::OffsetNotFound;

	std::vector<std::pair<void*, void*>> Infos;

	Infos.push_back({ObjectArray::FindClassFast("Object").GetAddress(), ObjectArray::FindObjectFast("Default__Object").GetAddress()});
	Infos.push_back({ObjectArray::FindClassFast("Field").GetAddress(), ObjectArray::FindObjectFast("Default__Field").GetAddress()});

	int MaxOffset = ObjectArray::FindClassFast("Class").GetStructSize();
	if (MaxOffset <= 0x100)
		MaxOffset = 0x400;

	this->UClass.ClassDefaultObject = OffsetFinder::FindOffset(Infos, sizeof(void*) * 5, MaxOffset);
	return this->UClass.ClassDefaultObject != OffsetFinder::OffsetNotFound;
}

bool FInGenOffsets::Init_UClass_InitImplementedInterfaces()
{
	this->UClass.ImplementedInterfaces = OffsetFinder::OffsetNotFound;

	if (this->UClass.ClassDefaultObject == OffsetFinder::OffsetNotFound)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "FindImplementedInterfacesOffset: UClass.ClassDefaultObject is not set.\n");
		return false;
	}

	// Recognised by shape rather than by a named interface.
	const void* ClassClass = ObjectArray::FindClassFast("Class").GetAddress();
	if (!ClassClass)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Init_UClass_InitImplementedInterfaces: Could not resolve the class of a UClass.\n");
		return false;
	}

	constexpr size_t kMaxSampledClasses   = 0x400;
	constexpr int32 kMaxPlausibleEntries  = 0x20;
	constexpr int32 kMaxVerifiedEntries   = 0x4;
	constexpr int32 kMinClassesWithIfaces = 0x2;

	std::vector<const uint8*> SampledClasses;
	for (const UEObject Obj : ObjectArray())
	{
		if (SampledClasses.size() >= kMaxSampledClasses)
			break;

		if (Obj.IsA(EClassCastFlags::Class))
			SampledClasses.push_back(static_cast<const uint8*>(Obj.GetAddress()));
	}

	int MaxOffset = ObjectArray::FindClassFast("Class").GetStructSize();
	if (MaxOffset <= 0x100)
		MaxOffset = 0x400;

	for (int32 Offset = this->UClass.ClassDefaultObject + sizeof(void*); Offset < MaxOffset; Offset += sizeof(void*))
	{
		int32 NumWithInterfaces = 0;
		bool bFoundGarbage      = false;

		for (const uint8* ClassPtr : SampledClasses)
		{
			const auto Interfaces = MD7::Globals::GMemory->Read<TArray<FImplementedInterface>>(reinterpret_cast<uintptr_t>(ClassPtr) + Offset);

			// Most classes implement nothing, so an empty array is the common case and says nothing
			// either way.
			if (Interfaces.Num() == 0 && !Interfaces.GetDataPtr())
				continue;

			if (!Interfaces.IsValid() || Interfaces.Num() > kMaxPlausibleEntries || !MD7::Globals::GMemory->IsAddressReadable(reinterpret_cast<uintptr_t>(Interfaces.GetDataPtr())))
			{
				bFoundGarbage = true;
				break;
			}

			// An interface entry leads to a UClass like any other, which random bytes do not.
			const int32 NumToVerify = std::min(Interfaces.Num(), kMaxVerifiedEntries);
			for (int32 i = 0; i < NumToVerify; i++)
			{
				if (Interfaces[i].InterfaceClass.GetClass().GetAddress() != ClassClass)
				{
					bFoundGarbage = true;
					break;
				}
			}

			if (bFoundGarbage)
				break;

			NumWithInterfaces++;
		}

		if (!bFoundGarbage && NumWithInterfaces >= kMinClassesWithIfaces)
		{
			this->UClass.ImplementedInterfaces = Offset;
			return true;
		}
	}

	return false;
}

bool FInGenOffsets::Init_Property_ElementSize()
{
	this->Property.ElementSize = OffsetFinder::OffsetNotFound;

	std::vector<std::pair<void*, int32_t>> Infos;

	UEStruct Guid = ObjectArray::FindStructFast("Guid");

	Infos.push_back({Guid.FindMember("A").GetAddress(), 0x04});
	Infos.push_back({Guid.FindMember("C").GetAddress(), 0x04});
	Infos.push_back({Guid.FindMember("D").GetAddress(), 0x04});

	this->Property.ElementSize = OffsetFinder::FindOffset(Infos, OffsetFinder::DefaultUObjectSize, OffsetFinder::DefaultMaxOffsetScan, MD7::Globals::GDecryptCallbacks.Property.ElementSize);
	return this->Property.ElementSize != OffsetFinder::OffsetNotFound;
}

bool FInGenOffsets::Init_Property_ArrayDim()
{
	this->Property.ArrayDim = OffsetFinder::OffsetNotFound;

	std::vector<std::pair<void*, int32_t>> Infos;

	UEStruct Guid = ObjectArray::FindStructFast("Guid");

	Infos.push_back({Guid.FindMember("A").GetAddress(), 0x01});
	Infos.push_back({Guid.FindMember("C").GetAddress(), 0x01});
	Infos.push_back({Guid.FindMember("D").GetAddress(), 0x01});

	if (this->Property.ElementSize == OffsetFinder::OffsetNotFound)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Init_Property_ArrayDim: Property.ElementSize is not set.\n");
		return false;
	}

	const int32_t FFieldMax = std::max({FField.Vft,
	                                    FField.Class,
	                                    FField.Owner,
	                                    FField.Next,
	                                    FField.Name,
	                                    FField.EditorOnlyMetadata});

	const int32_t MinOffset = InternalSettings::bUseFProperty ? FFieldMax + 4 : this->UField.Next + sizeof(void*);
	const int32_t MaxOffset = this->Property.ElementSize + 0x10;

	this->Property.ArrayDim = OffsetFinder::FindOffset(Infos, MinOffset, MaxOffset, MD7::Globals::GDecryptCallbacks.Property.ArrayDim);
	return this->Property.ArrayDim != OffsetFinder::OffsetNotFound;
}

bool FInGenOffsets::Init_Property_PropertyFlags()
{
	this->Property.PropertyFlags = OffsetFinder::OffsetNotFound;

	const UEStruct Guid  = ObjectArray::FindStructFast("Guid");
	const UEStruct Color = ObjectArray::FindStructFast("Color");

	constexpr EPropertyFlags CommonFlags =
	    EPropertyFlags::Edit |
	    EPropertyFlags::ZeroConstructor |
	    EPropertyFlags::SaveGame |
	    EPropertyFlags::IsPlainOldData |
	    EPropertyFlags::HasGetValueTypeHash;

	constexpr EPropertyFlags GuidFlags  = CommonFlags;
	constexpr EPropertyFlags ColorFlags = CommonFlags | EPropertyFlags::BlueprintVisible;

	constexpr std::array<EPropertyFlags, 4> FlagVariants = {
	    EPropertyFlags::NoDestructor,
	    EPropertyFlags::NoDestructor | EPropertyFlags::NativeAccessSpecifierPublic,
	    EPropertyFlags::None,
	    EPropertyFlags::NativeAccessSpecifierPublic};

	std::vector<std::pair<void*, EPropertyFlags>> Infos = {{Guid.FindMember("A").GetAddress(), EPropertyFlags::None},
	                                                       {Color.FindMember("R").GetAddress(), EPropertyFlags::None}};

	if (Infos[1].first == nullptr) [[unlikely]]
		Infos[1].first = Color.FindMember("r").GetAddress();

	if (Infos[0].first == nullptr || Infos[1].first == nullptr)
		return false;

	for (const EPropertyFlags Variant : FlagVariants)
	{
		Infos[0].second = GuidFlags | Variant;
		Infos[1].second = ColorFlags | Variant;

		const int FlagsOffset = OffsetFinder::FindOffset(Infos, OffsetFinder::DefaultUObjectSize, OffsetFinder::DefaultMaxOffsetScan, MD7::Globals::GDecryptCallbacks.Property.PropertyFlags);

		if (FlagsOffset != OffsetFinder::OffsetNotFound)
		{
			this->Property.PropertyFlags = FlagsOffset;
			return true;
		}
	}

	return false;
}

bool FInGenOffsets::Init_Property_OffsetInternal()
{
	this->Property.Offset_Internal = OffsetFinder::OffsetNotFound;

	std::vector<std::pair<void*, int32_t>> Infos;

	const UEStruct Color = ObjectArray::FindStructFast("Color");
	const UEStruct Guid  = ObjectArray::FindStructFast("Guid");

	Infos.push_back({Color.FindMember("B").GetAddress(), 0x00});
	Infos.push_back({Color.FindMember("G").GetAddress(), 0x01});
	Infos.push_back({Guid.FindMember("C").GetAddress(), 0x08});

	// Thanks to the ue5 dev who decided FColor::R should be spelled FColor::r
	if (Infos[2].first == nullptr) [[unlikely]]
		Infos[2].first = Color.FindMember("r").GetAddress();

	this->Property.Offset_Internal = OffsetFinder::FindOffset(Infos, OffsetFinder::DefaultUObjectSize, OffsetFinder::DefaultMaxOffsetScan, MD7::Globals::GDecryptCallbacks.Property.Offset_Internal);
	return this->Property.Offset_Internal != OffsetFinder::OffsetNotFound;
}

bool FInGenOffsets::Init_BoolProperty_Base()
{
	this->BoolProperty.Base = OffsetFinder::OffsetNotFound;

	if (this->Property.Offset_Internal == OffsetFinder::OffsetNotFound)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Init_BoolProperty_Base: Property.Offset_Internal is not set.\n");
		return false;
	}

	// Any bool property will do.
	constexpr size_t kMaxSamples = 0x10;

	std::vector<const uint8*> Samples;
	for (const UEObject Obj : ObjectArray())
	{
		if (Samples.size() >= kMaxSamples)
			break;

		if (!Obj.IsA(EClassCastFlags::Struct))
			continue;

		for (const UEProperty Property : Obj.Cast<UEStruct>().GetProperties())
		{
			if (!Property.IsType(EClassCastFlags::BoolProperty))
				continue;

			Samples.push_back(static_cast<const uint8*>(Property.GetAddress()));
			if (Samples.size() >= kMaxSamples)
				break;
		}
	}

	if (Samples.size() < 0x4)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Init_BoolProperty_Base: Only found {} bool properties to sample.\n", Samples.size());
		return false;
	}

	// FBoolProperty appends FieldSize, ByteOffset, ByteMask and FieldMask.
	/*
	 * bStrict additionally demands the relationship SetBoolSize() produces: a bitfield reports the
	 * same mask twice, and a native bool reports ByteMask 1 with FieldMask 255. Checking it is
	 * what distinguishes the real quad from four bytes that merely look plausible, and it only
	 * holds if the fields are in the declared order - so a reordered build falls through to the
	 * loose pass rather than being handed a wrong offset.
	 */
	const auto bLooksLikeBoolQuad = [](const uint8* At, bool bStrict) -> bool
	{
		const uint8 FieldSize  = At[0];
		const uint8 ByteOffset = At[1];
		const uint8 ByteMask   = At[2];
		const uint8 FieldMask  = At[3];

		if (FieldSize != 1 && FieldSize != 2 && FieldSize != 4 && FieldSize != 8)
			return false;

		if (ByteOffset >= FieldSize || ByteMask == 0 || FieldMask == 0)
			return false;

		const bool bSelectsOneBit     = (FieldMask & (FieldMask - 1)) == 0;
		const bool bSelectsNativeBool = FieldMask == 0xFF;

		if (!bSelectsOneBit && !bSelectsNativeBool)
			return false;

		if (!bStrict)
			return true;

		return ByteMask == FieldMask || (ByteMask == 0x1 && FieldMask == 0xFF);
	};

	const auto Scan = [&](bool bStrict) -> int32
	{
		for (int32 Offset = this->Property.Offset_Internal + static_cast<int32>(sizeof(int32)); Offset <= OffsetFinder::DefaultMaxOffsetScan; Offset++)
		{
			// Masks that vary between samples: a run of identical quads is as easily padding or a
			// repeated constant as it is the real field.
			std::unordered_set<uint8> SeenFieldMasks;
			bool bAllMatch = true;

			for (const uint8* Sample : Samples)
			{
				uint8 Quad[4] = {};
				if (!MD7::Globals::GMemory->ReadBytes(reinterpret_cast<uintptr_t>(Sample) + Offset, Quad, sizeof(Quad)) || !bLooksLikeBoolQuad(Quad, bStrict))
				{
					bAllMatch = false;
					break;
				}

				SeenFieldMasks.insert(Quad[3]);
			}

			if (bAllMatch && SeenFieldMasks.size() >= 2)
				return Offset;
		}

		return OffsetFinder::OffsetNotFound;
	};

	this->BoolProperty.Base = Scan(true);
	if (this->BoolProperty.Base == OffsetFinder::OffsetNotFound)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Warning, "Init_BoolProperty_Base: No offset matched SetBoolSize()'s mask relationship - the fields may be reordered. Falling back to a looser shape check.\n");
		this->BoolProperty.Base = Scan(false);
	}

	return this->BoolProperty.Base != OffsetFinder::OffsetNotFound;
}

bool FInGenOffsets::Init_EnumProperty_Base()
{
	this->EnumProperty.Base = OffsetFinder::OffsetNotFound;

	if (this->BoolProperty.Base == OffsetFinder::OffsetNotFound)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Init_EnumProperty_Base: BoolProperty.Base is not set.\n");
		return false;
	}

	this->EnumProperty.Base = this->BoolProperty.Base;

	std::vector<std::pair<void*, const void*>> Infos;

	const void* ComponentCreationMethod = ObjectArray::FindObjectFast("EComponentCreationMethod", EClassCastFlags::Enum).GetAddress();
	const void* AutoPossessAI           = ObjectArray::FindObjectFast("EAutoPossessAI", EClassCastFlags::Enum).GetAddress();

	if (!ComponentCreationMethod || !AutoPossessAI)
		return true;

	void* CreationMethodMember = ObjectArray::FindClassFast("ActorComponent").FindMember("CreationMethod", EClassCastFlags::EnumProperty).GetAddress();
	void* AutoPossessAIMember  = ObjectArray::FindClassFast("Pawn").FindMember("AutoPossessAI", EClassCastFlags::EnumProperty).GetAddress();

	// UE4.15 and below don't have EnumProperty
	if (!CreationMethodMember || !AutoPossessAIMember)
		return true;

	Infos.push_back({CreationMethodMember, ComponentCreationMethod});
	Infos.push_back({AutoPossessAIMember, AutoPossessAI});

	// EnumProperty::Enum is the 2nd member after 'NumericProperty UnderlayingType'
	const int32 MinOffset = this->Property.Offset_Internal != OffsetFinder::OffsetNotFound ? this->Property.Offset_Internal : OffsetFinder::DefaultUObjectSize;
	const int32 Ret       = OffsetFinder::FindOffset(Infos, MinOffset, OffsetFinder::DefaultMaxOffsetScan);
	if (Ret == OffsetFinder::OffsetNotFound)
		return true;

	this->EnumProperty.Base = Ret - static_cast<int32>(sizeof(void*));
	return true;
}

bool FInGenOffsets::Init_Property_SizeOf()
{
	this->Property.SizeOf = OffsetFinder::OffsetNotFound;

	if (this->BoolProperty.Base == OffsetFinder::OffsetNotFound)
		Init_BoolProperty_Base();
	if (this->EnumProperty.Base == OffsetFinder::OffsetNotFound && this->BoolProperty.Base != OffsetFinder::OffsetNotFound)
		Init_EnumProperty_Base();

	if (this->EnumProperty.Base == OffsetFinder::OffsetNotFound)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Init_Property_SizeOf: One or more required offsets are not set.\n");
		return false;
	}

	this->Property.SizeOf = this->EnumProperty.Base;
	return true;
}

bool FInGenOffsets::Init_ObjectProperty_PropertyClass()
{
	this->ObjectProperty.PropertyClass = OffsetFinder::OffsetNotFound;

	if (this->Property.SizeOf == OffsetFinder::OffsetNotFound)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Init_ObjectProperty_PropertyClass: Property.SizeOf is not set.\n");
		return false;
	}

	this->ObjectProperty.PropertyClass = this->Property.SizeOf;

	std::vector<std::pair<void*, void*>> Infos;

	const UEClass Controller = ObjectArray::FindClassFast("Controller");
	Infos.push_back({Controller.FindMember("PlayerState").GetAddress(), ObjectArray::FindClassFast("PlayerState").GetAddress()});
	Infos.push_back({Controller.FindMember("Pawn").GetAddress(), ObjectArray::FindClassFast("Pawn").GetAddress()});
	Infos.push_back({ObjectArray::FindClassFast("World").FindMember("PersistentLevel").GetAddress(), ObjectArray::FindClassFast("Level").GetAddress()});

	const int32 MinOffset = this->Property.Offset_Internal != OffsetFinder::OffsetNotFound ? this->Property.Offset_Internal : OffsetFinder::DefaultUObjectSize;
	const int32 Ret       = OffsetFinder::FindOffset(Infos, MinOffset, OffsetFinder::DefaultMaxOffsetScan);
	if (Ret != OffsetFinder::OffsetNotFound)
		this->ObjectProperty.PropertyClass = Ret;

	return true;
}

bool FInGenOffsets::Init_ByteProperty_Enum()
{
	this->ByteProperty.Enum = OffsetFinder::OffsetNotFound;

	if (this->Property.SizeOf == OffsetFinder::OffsetNotFound)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Init_ByteProperty_Enum: Property.SizeOf is not set.\n");
		return false;
	}

	this->ByteProperty.Enum = this->Property.SizeOf;

	std::vector<std::pair<void*, const void*>> Infos;

	const void* CollisionResponseEnum = ObjectArray::FindObjectFast("ECollisionResponse", EClassCastFlags::Enum).GetAddress();

	const UEStruct CollisionResponseContainer = ObjectArray::FindStructFast("CollisionResponseContainer");

	if (!CollisionResponseEnum || !CollisionResponseContainer)
		return true;

	const void* GameTraceChannel1 = CollisionResponseContainer.FindMember("GameTraceChannel1", EClassCastFlags::ByteProperty).GetAddress();
	const void* GameTraceChannel2 = CollisionResponseContainer.FindMember("GameTraceChannel2", EClassCastFlags::ByteProperty).GetAddress();

	if (!GameTraceChannel1 || !GameTraceChannel2)
		return true;

	Infos.push_back({const_cast<void*>(GameTraceChannel1), CollisionResponseEnum});
	Infos.push_back({const_cast<void*>(GameTraceChannel2), CollisionResponseEnum});

	const int32 MinOffset = this->Property.Offset_Internal != OffsetFinder::OffsetNotFound ? this->Property.Offset_Internal : OffsetFinder::DefaultUObjectSize;
	const int32 Ret       = OffsetFinder::FindOffset(Infos, MinOffset, OffsetFinder::DefaultMaxOffsetScan);
	if (Ret != OffsetFinder::OffsetNotFound)
		this->ByteProperty.Enum = Ret;

	return true;
}

bool FInGenOffsets::Init_StructProperty_Struct()
{
	this->StructProperty.Struct = OffsetFinder::OffsetNotFound;

	if (this->Property.SizeOf == OffsetFinder::OffsetNotFound)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Init_StructProperty_Struct: Property.SizeOf is not set.\n");
		return false;
	}

	this->StructProperty.Struct = this->Property.SizeOf;

	std::vector<std::pair<void*, const void*>> Infos;

	const void* VectorClass = ObjectArray::FindStructFast("Vector").GetAddress();

	if (VectorClass == nullptr)
		VectorClass = ObjectArray::FindClassFast("vector").GetAddress();

	const UEStruct TwoVectorsStruct = ObjectArray::FindStructFast("TwoVectors");

	if (!VectorClass || !TwoVectorsStruct)
		return true;

	const void* V1 = TwoVectorsStruct.FindMember("v1", EClassCastFlags::StructProperty).GetAddress();
	const void* V2 = TwoVectorsStruct.FindMember("v2", EClassCastFlags::StructProperty).GetAddress();

	if (!V1 || !V2)
		return true;

	Infos.push_back({const_cast<void*>(V1), VectorClass});
	Infos.push_back({const_cast<void*>(V2), VectorClass});

	const int32 MinOffset = this->Property.Offset_Internal != OffsetFinder::OffsetNotFound ? this->Property.Offset_Internal : OffsetFinder::DefaultUObjectSize;
	const int32 Ret       = OffsetFinder::FindOffset(Infos, MinOffset, OffsetFinder::DefaultMaxOffsetScan);
	if (Ret != OffsetFinder::OffsetNotFound)
		this->StructProperty.Struct = Ret;

	return true;
}

bool FInGenOffsets::Init_DelegateProperty_SignatureFunction()
{
	this->DelegateProperty.SignatureFunction = OffsetFinder::OffsetNotFound;

	if (this->Property.SizeOf == OffsetFinder::OffsetNotFound)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Init_DelegateProperty_SignatureFunction: Property.SizeOf is not set.\n");
		return false;
	}

	this->DelegateProperty.SignatureFunction = this->Property.SizeOf;

	std::vector<std::pair<void*, const void*>> Infos;

	const void* DelegateSignature = ObjectArray::FindObjectFast("TimerDynamicDelegate__DelegateSignature", EClassCastFlags::Function).GetAddress();

	const UEStruct TwoVectorsStruct = ObjectArray::FindStructFast("TwoVectors");

	if (!DelegateSignature || !TwoVectorsStruct)
		return true;

	const void* Delegate1 = ObjectArray::FindObjectFast<UEFunction>("K2_GetTimerElapsedTimeDelegate", EClassCastFlags::Function).FindMember("Delegate", EClassCastFlags::DelegateProperty).GetAddress();
	const void* Delegate2 = ObjectArray::FindObjectFast<UEFunction>("K2_GetTimerRemainingTimeDelegate", EClassCastFlags::Function).FindMember("Delegate", EClassCastFlags::DelegateProperty).GetAddress();

	if (!Delegate1 || !Delegate2)
		return true;

	Infos.push_back({const_cast<void*>(Delegate1), DelegateSignature});
	Infos.push_back({const_cast<void*>(Delegate2), DelegateSignature});

	const int32 MinOffset = this->Property.Offset_Internal != OffsetFinder::OffsetNotFound ? this->Property.Offset_Internal : OffsetFinder::DefaultUObjectSize;
	const int32 Ret       = OffsetFinder::FindOffset(Infos, MinOffset, OffsetFinder::DefaultMaxOffsetScan);
	if (Ret != OffsetFinder::OffsetNotFound)
		this->DelegateProperty.SignatureFunction = Ret;

	return true;
}

bool FInGenOffsets::Init_ArrayProperty_Inner()
{
	this->ArrayProperty.Inner = OffsetFinder::OffsetNotFound;

	if (this->Property.SizeOf == OffsetFinder::OffsetNotFound)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Init_ArrayProperty_Inner: Property.SizeOf is not set.\n");
		return false;
	}

	this->ArrayProperty.Inner = this->Property.SizeOf;

	if (InternalSettings::bUseFProperty)
	{
		if (const UEProperty Property = ObjectArray::FindClassFast("GameViewportClient").FindMember("DebugProperties", EClassCastFlags::ArrayProperty))
		{
			void* AddressToCheck = reinterpret_cast<void*>(MD7::Globals::GMemory->Read<uintptr_t>(reinterpret_cast<uintptr_t>(Property.GetAddress()) + this->Property.SizeOf));

			if (!MD7::Globals::GMemory->IsAddressReadable(reinterpret_cast<uintptr_t>(AddressToCheck)))
			{
				this->ArrayProperty.Inner = this->Property.SizeOf + sizeof(void*);
			}
		}
	}

	return true;
}

bool FInGenOffsets::Init_SetProperty_ElementProp()
{
	this->SetProperty.ElementProp = OffsetFinder::OffsetNotFound;

	if (this->Property.SizeOf == OffsetFinder::OffsetNotFound)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Init_SetProperty_ElementProp: Property.SizeOf is not set.\n");
		return false;
	}

	this->SetProperty.ElementProp = this->Property.SizeOf;

	if (InternalSettings::bUseFProperty)
	{
		if (const auto Object = ObjectArray::FindStructFast("LevelCollection").FindMember("Levels", EClassCastFlags::SetProperty))
		{
			const void* AddressToCheck = reinterpret_cast<void*>(MD7::Globals::GMemory->Read<uintptr_t>(reinterpret_cast<uintptr_t>(Object.GetAddress()) + Property.SizeOf));

			if (!MD7::Globals::GMemory->IsAddressReadable(reinterpret_cast<uintptr_t>(AddressToCheck)))
			{
				this->SetProperty.ElementProp = this->Property.SizeOf + sizeof(void*);
			}
		}
	}

	return true;
}

bool FInGenOffsets::Init_MapProperty_Base()
{
	this->MapProperty.Base = OffsetFinder::OffsetNotFound;

	if (this->Property.SizeOf == OffsetFinder::OffsetNotFound)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Init_MapProperty_Base: Property.SizeOf is not set.\n");
		return false;
	}

	this->MapProperty.Base = this->Property.SizeOf;

	if (InternalSettings::bUseFProperty)
	{
		if (const auto Object = ObjectArray::FindClassFast("UserDefinedEnum").FindMember("DisplayNameMap", EClassCastFlags::MapProperty))
		{
			const void* AddressToCheck = reinterpret_cast<void*>(MD7::Globals::GMemory->Read<uintptr_t>(reinterpret_cast<uintptr_t>(Object.GetAddress()) + Property.SizeOf));

			if (!MD7::Globals::GMemory->IsAddressReadable(reinterpret_cast<uintptr_t>(AddressToCheck)))
			{
				this->MapProperty.Base = this->Property.SizeOf + sizeof(void*);
			}
		}
	}

	return true;
}

/* InSDK -> ULevel */
void FInSDKOffsets::InitLevelActorsOffset()
{
	this->ULevel.Actors = OffsetFinder::OffsetNotFound;

	UEObject Level = nullptr;
	uintptr_t Lvl  = 0x0;

	const int MaxNumObjectsConsidered = ObjectArray::Num();
	int NumObjectsConsidered          = 0;

	for (UEObject Obj : ObjectArray())
	{
		if (NumObjectsConsidered++ >= MaxNumObjectsConsidered)
			break;

		if (Obj.HasAnyFlags(EObjectFlags::ClassDefaultObject) || !Obj.IsA(EClassCastFlags::Level))
			continue;

		Level = Obj;
		Lvl   = reinterpret_cast<uintptr_t>(Obj.GetAddress());
		break;
	}

	if (Lvl == 0x0)
		return;

	/*
	class ULevel : public UObject
	{
	    FURL URL;
	    TArray<AActor*> Actors;
	    TArray<AActor*> GCActors;
	};

	SearchStart = sizeof(UObject) + sizeof(FURL)
	SearchEnd = offsetof(ULevel, OwningWorld)
	*/
	UEClass UObjectClass = ObjectArray::FindClassFast("Object");
	if (!UObjectClass)
		UObjectClass = ObjectArray::FindClassFast("object");

	const UEStruct FURLStruct = ObjectArray::FindObjectFast<UEStruct>("URL", EClassCastFlags::Struct);

	const UEProperty Level_OwningWorldProperty = Level.GetClass().FindMember("OwningWorld");

	if (!UObjectClass || !FURLStruct || !Level_OwningWorldProperty)
		return;

	const int32 SearchStart = UObjectClass.GetStructSize() + FURLStruct.GetStructSize();
	const int32 SearchEnd   = Level_OwningWorldProperty.GetOffset();

	for (int i = SearchStart; i <= (SearchEnd - int(sizeof(TArray<void*>))); i += sizeof(void*))
	{
		const auto ActorArray = MD7::Globals::GMemory->Read<TArray<void*>>(Lvl + i);

		if (ActorArray.IsValid() && MD7::Globals::GMemory->IsAddressReadable(reinterpret_cast<uintptr_t>(ActorArray.GetDataPtr())))
		{
			this->ULevel.Actors = i;
			return;
		}
	}
}

void FInSDKOffsets::InitDatatableRowMapOffset()
{
	this->UDataTable.RowMap = OffsetFinder::OffsetNotFound;

	const UEClass DataTable = ObjectArray::FindClassFast("DataTable");

	constexpr int32 UObjectOuterSize = sizeof(void*);
	constexpr int32 RowStructSize    = sizeof(void*);

	if (!DataTable)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Warning, "InitDatatableRowMapOffset: [DataTable] Couldn't find \"DataTable\" class, assuming default layout.\n");
		this->UDataTable.RowMap = (MD7::Globals::GOffsets.UObject.Outer + UObjectOuterSize + RowStructSize);
		return;
	}

	UEProperty RowStructProp = DataTable.FindMember("RowStruct", EClassCastFlags::ObjectProperty);

	if (!RowStructProp)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Warning, "InitDatatableRowMapOffset: [DataTable] Couldn't find \"RowStruct\" property, assuming default layout.\n");
		this->UDataTable.RowMap = (MD7::Globals::GOffsets.UObject.Outer + UObjectOuterSize + RowStructSize);
		return;
	}

	this->UDataTable.RowMap = RowStructProp.GetOffset() + RowStructProp.GetSize();
}

void FInSDKOffsets::InitUEngineAndUWorld()
{
	std::vector<std::string> ClassNames;
	if (!MD7::Globals::GSettings.CppGenerator.bForceNoGEngineInSDK)
		ClassNames.push_back("Engine");
	else
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "InitUEngineAndUWorld: bForceNoGEngineInSDK is set, SDK will find GEngine from ObjectArray at runtime.\n");

	if (!MD7::Globals::GSettings.CppGenerator.bForceNoGWorldInSDK)
		ClassNames.push_back("World");
	else
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "InitUEngineAndUWorld: bForceNoGWorldInSDK is set, SDK will find GWorld via GEngine->GameViewport->World at runtime.\n");

	if (ClassNames.empty())
		return;

	const std::unordered_map<std::string, uintptr_t> Offsets = OffsetFinder::FindStaticOffsets(ClassNames);

	if (auto It = Offsets.find("Engine"); It != Offsets.end())
		this->Statics.GEngine = It->second;
	if (auto It = Offsets.find("World"); It != Offsets.end())
		this->Statics.GWorld = It->second;

	if (this->Statics.GEngine == 0 && !MD7::Globals::GSettings.CppGenerator.bForceNoGEngineInSDK)
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "InitUEngineAndUWorld: GEngine static offset wasn't found, SDK will fall back to getting GEngine from ObjectArray at runtime.\n");

	if (this->Statics.GWorld == 0 && !MD7::Globals::GSettings.CppGenerator.bForceNoGWorldInSDK)
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "InitUEngineAndUWorld: GWorld static offset wasn't found, SDK will fall back to getting GWorld via GEngine->GameViewport->World at runtime.\n");
}

void FInSDKOffsets::InitFText()
{
	/* ---- Detection tuning ---- */
	constexpr int32 kMaxTextCandidates = 512;    // populated FText addresses gathered before searching
	constexpr int32 kProbeCandidates   = 32;     // candidates used by the cheap shortlisting pass
	constexpr int32 kMinAcceptHits     = 4;      // decoded strings required to accept a pair outright
	constexpr int32 kMaxStringScan     = 0x80;   // how far into the text data to look for the FString
	constexpr int32 kMaxTextDataScan   = 0x20;   // how far into an FText to look for the text data pointer
	constexpr int32 kMaxFStringLen     = 0x1000; // largest plausible FString ArrayNum
	constexpr int32 kPtrSize           = static_cast<int32>(sizeof(void*));

	int32 FTextSize = 0;

	const UEFunction Conv_StringToText = ObjectArray::FindObjectFast<UEFunction>("Conv_StringToText", EClassCastFlags::Function);
	if (Conv_StringToText)
	{
		for (UEProperty Prop : Conv_StringToText.GetProperties())
		{
			if (Prop.HasPropertyFlags(EPropertyFlags::ReturnParm))
			{
				FTextSize = Prop.GetSize();
				break;
			}
		}
	}

	if (!FTextSize)
	{
		const int MaxNumObjectsConsidered = ObjectArray::Num();
		int NumObjectsConsidered          = 0;

		for (UEObject Obj : ObjectArray())
		{
			if (NumObjectsConsidered++ >= MaxNumObjectsConsidered)
				break;

			if (!Obj.IsA(EClassCastFlags::Struct))
				continue;

			for (UEProperty Prop : Obj.Cast<UEStruct>().GetProperties())
			{
				if (Prop.IsA(EClassCastFlags::TextProperty))
				{
					FTextSize = Prop.GetSize();
					break;
				}
			}

			if (FTextSize)
				break;
		}
	}

	if (!FTextSize)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "InitFText: FText size could not be determined!\n");
		return;
	}

	this->FText.SizeOf = FTextSize;

	/* Every TextProperty offset of every class, so no text field on an object is missed. */
	std::unordered_map<void*, std::vector<int32>> TextPropOffsetsByClass;

	const int MaxNumObjectsConsidered = ObjectArray::Num();
	int NumObjectsConsidered          = 0;

	for (UEObject Obj : ObjectArray())
	{
		if (NumObjectsConsidered++ >= MaxNumObjectsConsidered)
			break;

		if (!Obj.IsA(EClassCastFlags::Class))
			continue;

		UEClass Class = Obj.Cast<UEClass>();
		for (UEProperty Prop : Class.GetProperties())
		{
			if (Prop.IsA(EClassCastFlags::TextProperty))
				TextPropOffsetsByClass[Class.GetAddress()].push_back(Prop.GetOffset());
		}
	}

	if (TextPropOffsetsByClass.empty())
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "InitFText: No class declares a TextProperty!\n");
		return;
	}

	/*
	 * Sampled with a stride across the whole array rather than sequentially from index
	 * 0. Sequential order is creation order, so the low indices are saturated with
	 * engine classes, CDOs and template objects - their TextProperty fields are the
	 * default-constructed empty FText singleton, never real text. A cap on how many
	 * objects to visit therefore stopped before ever reaching a runtime instance (a
	 * spawned widget, an active dialogue line) that actually holds localized text.
	 */
	constexpr int32 kMaxObjectsToScan   = 20000; // objects visited, spread across the whole array
	constexpr int32 kMaxRawCandidates   = 4096;  // populated addresses gathered before filtering
	constexpr int32 kTargetDistinctText = 64;    // distinct FText values wanted before settling

	std::vector<uintptr_t> RawCandidates;
	RawCandidates.reserve(kMaxRawCandidates);

	std::unordered_set<uintptr_t> DistinctTextValues;

	const int32 NumObjects = ObjectArray::Num();
	const int32 Stride     = std::max(1, NumObjects / kMaxObjectsToScan);

	int32 ObjectsScanned = 0;

	const auto Gather = [&](int32 IndexStride, int32 SkipMultiplesOf)
	{
		for (int32 Index = 0; Index < NumObjects && static_cast<int32>(RawCandidates.size()) < kMaxRawCandidates; Index += IndexStride)
		{
			if (static_cast<int32>(DistinctTextValues.size()) >= kTargetDistinctText)
				return;

			if (SkipMultiplesOf > 1 && Index % SkipMultiplesOf == 0)
				continue;

			const UEObject Instance = ObjectArray::GetByIndex(Index);
			if (!Instance)
				continue;

			ObjectsScanned++;

			const uintptr_t InstanceAddr = reinterpret_cast<uintptr_t>(Instance.GetAddress());

			/* The full chain, so fields inherited at any depth are sampled. */
			for (UEClass Class = Instance.GetClass(); Class; Class = Class.GetSuper().Cast<UEClass>())
			{
				const auto It = TextPropOffsetsByClass.find(Class.GetAddress());
				if (It == TextPropOffsetsByClass.end())
					continue;

				for (int32 Offset : It->second)
				{
					const uintptr_t TextAddr = InstanceAddr + Offset;

					bool bPopulated = false;
					for (int32 Slot = 0; Slot + kPtrSize <= FTextSize && !bPopulated; Slot += kPtrSize)
						bPopulated = MD7::Globals::GMemory->IsAddressReadable(MD7::Globals::GMemory->Read<uintptr_t>(TextAddr + Slot));

					if (bPopulated)
					{
						RawCandidates.push_back(TextAddr);
						DistinctTextValues.insert(MD7::Globals::GMemory->Read<uintptr_t>(TextAddr));
					}
				}
			}
		}
	};

	Gather(Stride, 0);

	/*
	 * Nearly every TextProperty holds the shared empty FText, so a strided sample can come back
	 * with only a couple of distinguishable values - and whether any of those happens to be a
	 * plain, directly-stored string decides the whole search. Visiting the objects the stride
	 * skipped costs one pass and makes that far less of a lottery.
	 */
	if (static_cast<int32>(DistinctTextValues.size()) < kTargetDistinctText && Stride > 1)
		Gather(1, Stride);

	if (RawCandidates.empty())
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "InitFText: No populated FText instances found!\n");
		return;
	}

	/*
	 * FText::GetEmpty() returns one process-wide shared instance, so every field that
	 * was never localized - which most TextProperty fields on most objects are -
	 * points at the exact same TextData value. That value is virtually always the
	 * single most common one in the pool, so discarding it leaves only instances that
	 * were actually assigned real text, without needing to know FTextData's true
	 * layout (which varies across engine versions) to tell them apart.
	 */
	std::unordered_map<uintptr_t, int32> FirstPointerHits;
	FirstPointerHits.reserve(RawCandidates.size());
	for (uintptr_t Addr : RawCandidates)
		FirstPointerHits[MD7::Globals::GMemory->Read<uintptr_t>(Addr)]++;

	uintptr_t DominantValue = 0;
	int32 DominantCount     = 0;
	for (const auto& [Value, Count] : FirstPointerHits)
	{
		if (Count > DominantCount)
		{
			DominantValue = Value;
			DominantCount = Count;
		}
	}

	std::vector<uintptr_t> TextCandidates;
	TextCandidates.reserve(std::min(static_cast<int32>(RawCandidates.size()), kMaxTextCandidates));
	for (uintptr_t Addr : RawCandidates)
	{
		if (static_cast<int32>(TextCandidates.size()) >= kMaxTextCandidates)
			break;

		// Excluded everywhere a genuinely distinct value exists; kept only if every
		// candidate found turned out to share it, since a shared value is still better
		// evidence than none.
		if (MD7::Globals::GMemory->Read<uintptr_t>(Addr) == DominantValue && DominantCount < static_cast<int32>(RawCandidates.size()))
			continue;

		TextCandidates.push_back(Addr);
	}

	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info,
	                               "InitFText: {} Populated FText instance(s) from {} objects across {} class(es), {} after excluding the shared empty value (seen {} times)\n",
	                               RawCandidates.size(),
	                               ObjectsScanned,
	                               TextPropOffsetsByClass.size(),
	                               TextCandidates.size(),
	                               DominantCount);

	if (TextCandidates.empty())
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "InitFText: Every populated instance shared the same value; none were distinguishable as real text.\n");
		return;
	}

	/*
	 * Game text is routinely non-ASCII, so a decoded string is rejected only for control
	 * characters rather than for leaving a printable range that CJK would fail.
	 */
	auto IsPlausibleText = [](const auto& Str) -> bool
	{
		if (Str.empty())
			return false;

		for (auto Ch : Str)
		{
			const uint32 Code = static_cast<uint32>(Ch);
			if (Code < 0x20 && Code != '\n' && Code != '\r' && Code != '\t')
				return false;
		}

		return true;
	};

	/*
	 * Decodes the string at a candidate offset pair and reports whether it round-trips.
	 *
	 * FString stores ArrayNum including the null terminator, so reading ArrayNum
	 * characters must yield exactly ArrayNum - 1 before the first NUL. That only holds
	 * when the buffer really is an FString of that length, which is a far stronger
	 * signal than a readable pointer and a plausible-looking count.
	 */
	auto TryDecodeText = [&IsPlausibleText](uintptr_t TextAddr, int32 TextDataOffset, int32 StringOffset, bool bTryChar16, std::wstring* OutText) -> bool
	{
		const uintptr_t TextData = MD7::Globals::GMemory->Read<uintptr_t>(TextAddr + TextDataOffset);
		if (!MD7::Globals::GMemory->IsAddressReadable(TextData))
			return false;

		const uintptr_t StringAddr = TextData + StringOffset;
		if (!MD7::Globals::GMemory->IsAddressReadable(StringAddr, sizeof(uintptr_t) + 2 * sizeof(int32)))
			return false;

		const uintptr_t Data = MD7::Globals::GMemory->Read<uintptr_t>(StringAddr);
		const int32 ArrayNum = MD7::Globals::GMemory->Read<int32>(StringAddr + sizeof(uintptr_t));
		const int32 ArrayMax = MD7::Globals::GMemory->Read<int32>(StringAddr + sizeof(uintptr_t) + sizeof(int32));

		if (ArrayNum < 2 || ArrayNum > ArrayMax || ArrayMax > kMaxFStringLen || !MD7::Globals::GMemory->IsAddressReadable(Data))
			return false;

		const int32 CharCount = ArrayNum - 1;

		if (bTryChar16)
		{
			const std::u16string Str = MD7::Globals::GMemory->ReadUTF16(Data, ArrayNum);
			if (static_cast<int32>(Str.length()) != CharCount || !IsPlausibleText(Str))
				return false;

			if (OutText)
				*OutText = Utils::String::UTF16ToWString(Str);
		}
		else
		{
			const std::u32string Str = MD7::Globals::GMemory->ReadUTF32(Data, ArrayNum);
			if (static_cast<int32>(Str.length()) != CharCount || !IsPlausibleText(Str))
				return false;

			if (OutText)
				*OutText = Utils::String::UTF32ToWString(Str);
		}

		return true;
	};

	/*
	 * FText and FName share TCHAR, so the width the analyzer already derived from name
	 * strings is tried first and only overturned by strictly stronger evidence.
	 */
	const bool bPreferChar16 = InternalSettings::bUseChar16String;

	struct FPairScore
	{
		int32 TextDataOffset = -1;
		int32 StringOffset   = -1;
		int32 Char16Hits     = 0;
		int32 Char32Hits     = 0;

		int32 TotalHits() const { return Char16Hits + Char32Hits; }
		bool bIsChar16() const { return Char16Hits >= Char32Hits; }
	};

	auto ScorePair = [&](int32 TextDataOffset, int32 StringOffset, int32 Limit) -> FPairScore
	{
		FPairScore Score;
		Score.TextDataOffset = TextDataOffset;
		Score.StringOffset   = StringOffset;

		const int32 Count = std::min(static_cast<int32>(TextCandidates.size()), Limit);
		for (int32 i = 0; i < Count; i++)
		{
			if (TryDecodeText(TextCandidates[i], TextDataOffset, StringOffset, bPreferChar16, nullptr))
				bPreferChar16 ? Score.Char16Hits++ : Score.Char32Hits++;
			else if (TryDecodeText(TextCandidates[i], TextDataOffset, StringOffset, !bPreferChar16, nullptr))
				bPreferChar16 ? Score.Char32Hits++ : Score.Char16Hits++;
		}

		return Score;
	};

	/* Shortlist cheaply, then score only the pairs that showed something. */
	FPairScore Best;
	const int32 TextDataLimit = std::min(FTextSize, kMaxTextDataScan);

	for (int32 TextDataOffset = 0; TextDataOffset + kPtrSize <= TextDataLimit; TextDataOffset += kPtrSize)
	{
		for (int32 StringOffset = 0; StringOffset <= kMaxStringScan; StringOffset += kPtrSize)
		{
			if (ScorePair(TextDataOffset, StringOffset, kProbeCandidates).TotalHits() == 0)
				continue;

			const FPairScore Full = ScorePair(TextDataOffset, StringOffset, static_cast<int32>(TextCandidates.size()));
			if (Full.TotalHits() > Best.TotalHits())
				Best = Full;
		}
	}

	if (Best.TotalHits() == 0)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "InitFText: No (TextData, InTextDataString) pair decoded a string - dumping sample candidates for diagnosis.\n");

		/*
		 * Every offset combination failed against every candidate, which the blind
		 * search alone cannot explain further - it means either the assumed FTextData
		 * layout (a raw FString at some offset) does not hold for this engine build, or
		 * the candidates found are all genuinely empty text. Dumping the raw bytes lets
		 * that be told apart by inspection instead of guessed at.
		 */
		auto DumpMemoryRegion = [](uintptr_t Address, int32 Bytes, const char* Indent) -> void
		{
			std::vector<uint8_t> Block(static_cast<size_t>(Bytes), 0);
			if (!MD7::Globals::GMemory->IsAddressReadable(Address, static_cast<size_t>(Bytes)) || !MD7::Globals::GMemory->ReadBytes(Address, Block.data(), Block.size()))
			{
				MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "{}<unreadable at 0x{:X}>\n", Indent, Address);
				return;
			}

			for (int32 Offset = 0; Offset + kPtrSize <= Bytes; Offset += kPtrSize)
			{
				uintptr_t Qword = 0;
				memcpy(&Qword, Block.data() + static_cast<size_t>(Offset), sizeof(uintptr_t));

				std::string Ascii;
				for (int32 i = 0; i < kPtrSize; i++)
				{
					const uint8 Ch = Block[static_cast<size_t>(Offset + i)];
					Ascii.push_back((Ch >= 0x20 && Ch <= 0x7E) ? static_cast<char>(Ch) : '.');
				}

				MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "{}+0x{:03X}  0x{:016X}  {}  {}\n", Indent, Offset, Qword, MD7::Globals::GMemory->IsAddressReadable(Qword) ? "R" : "-", Ascii);
			}
		};

		constexpr int32 kDumpCandidates = 3;    // sample instances dumped
		constexpr int32 kDumpTextBytes  = 0x30; // bytes of the FText struct itself
		constexpr int32 kDumpDataBytes  = 0x60; // bytes of whatever each pointer inside it leads to

		for (int32 i = 0; i < std::min(kDumpCandidates, static_cast<int32>(TextCandidates.size())); i++)
		{
			const uintptr_t TextAddr = TextCandidates[i];
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "[FText] Candidate {} at 0x{:X}\n", i, TextAddr);
			DumpMemoryRegion(TextAddr, kDumpTextBytes, "[FText]   ");

			for (int32 Offset = 0; Offset + kPtrSize <= kDumpTextBytes; Offset += kPtrSize)
			{
				const uintptr_t Target = MD7::Globals::GMemory->Read<uintptr_t>(TextAddr + Offset);
				if (!MD7::Globals::GMemory->IsAddressReadable(Target))
					continue;

				MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "[FText]   Follow +0x{:02X} -> 0x{:X}\n", Offset, Target);
				DumpMemoryRegion(Target, kDumpDataBytes, "[FText]     ");
			}
		}

		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "InitFText: Using default offsets.\n");
		return;
	}

	this->FText.TextData         = Best.TextDataOffset;
	this->FText.InTextDataString = Best.StringOffset;

	if (Best.bIsChar16() != bPreferChar16)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Warning, "InitFText: FText decoded as UTF{} but names indicated UTF{}, switching.\n", Best.bIsChar16() ? "16" : "32", bPreferChar16 ? "16" : "32");
		InternalSettings::bUseChar16String = Best.bIsChar16();
	}

	std::wstring Sample;
	for (uintptr_t TextAddr : TextCandidates)
	{
		if (TryDecodeText(TextAddr, Best.TextDataOffset, Best.StringOffset, Best.bIsChar16(), &Sample))
			break;
	}

	const ELogLevel Level = Best.TotalHits() >= kMinAcceptHits ? ELogLevel::Info : ELogLevel::Warning;
	MD7::Globals::GLogger.FmtWrite(Level, "InitFText: TextData+0x{:X}, InTextDataString+0x{:X} decoded {}/{} instance(s) as UTF{}.\n", Best.TextDataOffset, Best.StringOffset, Best.TotalHits(), TextCandidates.size(), Best.bIsChar16() ? "16" : "32");

	if (!Sample.empty())
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "InitFText: Sample text \"{}\"\n", Utils::String::WStringToString(Sample));
}

void FInSDKOffsets::InitWeakObjectPtrSize()
{
	/* If the ParticleSystemComponent class or the AutoAttachParent member weren't found, fallback to looping MD7::Globals::GObjects and looking for a WeakObjectProperty. */
	auto OnPropertyNotFound = [&]() -> void
	{
		const int MaxNumObjectsConsidered = ObjectArray::Num();
		int NumObjectsConsidered          = 0;

		for (UEObject Obj : ObjectArray())
		{
			if (NumObjectsConsidered++ >= MaxNumObjectsConsidered)
				break;

			if (!Obj.IsA(EClassCastFlags::Struct))
				continue;

			for (UEProperty Prop : Obj.Cast<UEClass>().GetProperties())
			{
				if (Prop.IsA(EClassCastFlags::WeakObjectProperty))
				{
					this->WeakObjectProperty.SizeOf = Prop.GetSize();
					return;
				}
			}
		}
	};

	const UEClass ParticleSystemComponentClass = ObjectArray::FindClassFast("ParticleSystemComponent");

	if (!ParticleSystemComponentClass)
		return OnPropertyNotFound();

	const UEProperty AutoAttachParentProp = ParticleSystemComponentClass.FindMember("AutoAttachParent", EClassCastFlags::WeakObjectProperty);

	if (!AutoAttachParentProp)
		return OnPropertyNotFound();

	this->WeakObjectProperty.SizeOf = AutoAttachParentProp.GetSize();
}

void FInSDKOffsets::InitTDelegateSize()
{
	/* If the AudioComponent class or the OnQueueSubtitles member weren't found, fallback to looping MD7::Globals::GObjects and looking for a Delegate. */
	auto OnPropertyNotFound = [&]() -> void
	{
		const int MaxNumObjectsConsidered = ObjectArray::Num();
		int NumObjectsConsidered          = 0;

		for (UEObject Obj : ObjectArray())
		{
			if (NumObjectsConsidered++ >= MaxNumObjectsConsidered)
				break;

			if (!Obj.IsA(EClassCastFlags::Struct))
				continue;

			for (UEProperty Prop : Obj.Cast<UEClass>().GetProperties())
			{
				if (Prop.IsA(EClassCastFlags::DelegateProperty))
				{
					this->DelegateProperty.SizeOf = Prop.GetSize();
					return;
				}
			}
		}
	};

	const UEClass AudioComponentClass = ObjectArray::FindClassFast("AudioComponent");

	if (!AudioComponentClass)
		return OnPropertyNotFound();

	const UEProperty OnQueueSubtitlesProp = AudioComponentClass.FindMember("OnQueueSubtitles", EClassCastFlags::DelegateProperty);

	if (!OnQueueSubtitlesProp)
		return OnPropertyNotFound();

	this->DelegateProperty.SizeOf = OnQueueSubtitlesProp.GetSize();
}

void FInSDKOffsets::InitFFieldPathSize()
{
	if (!InternalSettings::bUseFProperty)
		return;

	/* If the SetFieldPathPropertyByName function or the Value parameter weren't found, fallback to looping MD7::Globals::GObjects and looking for a Delegate. */
	auto OnPropertyNotFound = [&]() -> void
	{
		const int MaxNumObjectsConsidered = ObjectArray::Num();
		int NumObjectsConsidered          = 0;

		for (UEObject Obj : ObjectArray())
		{
			if (NumObjectsConsidered++ >= MaxNumObjectsConsidered)
				break;

			if (!Obj.IsA(EClassCastFlags::Struct))
				continue;

			for (UEProperty Prop : Obj.Cast<UEClass>().GetProperties())
			{
				if (Prop.IsA(EClassCastFlags::FieldPathProperty))
				{
					this->FieldPathProperty.SizeOf = Prop.GetSize();
					return;
				}
			}
		}
	};

	const UEFunction SetFieldPathPropertyByNameFunc = ObjectArray::FindObjectFast<UEFunction>("SetFieldPathPropertyByName", EClassCastFlags::Function);

	if (!SetFieldPathPropertyByNameFunc)
		return OnPropertyNotFound();

	const UEProperty ValueParamProp = SetFieldPathPropertyByNameFunc.FindMember("Value", EClassCastFlags::FieldPathProperty);

	if (!ValueParamProp)
		return OnPropertyNotFound();

	this->FieldPathProperty.SizeOf = ValueParamProp.GetSize();
}

void FInSDKOffsets::InitTMulticastInlineDelegateSize()
{
	/* If the AudioComponent class or the OnQueueSubtitles member weren't found, fallback to looping MD7::Globals::GObjects and looking for a Delegate. */
	auto OnPropertyNotFound = [&]() -> void
	{
		const int MaxNumObjectsConsidered = ObjectArray::Num();
		int NumObjectsConsidered          = 0;

		for (UEObject Obj : ObjectArray())
		{
			if (NumObjectsConsidered++ >= MaxNumObjectsConsidered)
				break;

			if (!Obj.IsA(EClassCastFlags::Struct))
				continue;

			for (UEProperty Prop : Obj.Cast<UEClass>().GetProperties())
			{
				if (Prop.IsA(EClassCastFlags::MulticastInlineDelegateProperty))
				{
					this->MulticastInlineDelegateProperty.SizeOf = Prop.GetSize();
					return;
				}
			}
		}
	};

	const UEClass EmitterClass = ObjectArray::FindClassFast("Emitter");

	if (!EmitterClass)
		return OnPropertyNotFound();

	const UEProperty OnParticleSpawn = EmitterClass.FindMember("OnParticleSpawn", EClassCastFlags::MulticastDelegateProperty);

	if (!OnParticleSpawn)
		return OnPropertyNotFound();

	this->MulticastInlineDelegateProperty.SizeOf = OnParticleSpawn.GetSize();
}

void FInSDKOffsets::InitProcessEvent()
{
	/* ---- Detection tuning ---- */
	constexpr int32 kMaxVTableEntries = 100;   // virtual slots probed
	constexpr int32 kScanBytes        = 0x400; // bytes of each virtual decoded before next-function detection kicks in
	constexpr int32 kMinScore         = 4;     // distinct signals required to accept a slot
	constexpr int32 kMinStorePairs    = 3;     // callee-saved STP pairs expected in a ProcessEvent prologue (ARM64)

	// ProcessEvent may reference the outer FUObjectArray or the ObjObjects sub-struct
	// embedded within it, so anchors are matched by proximity rather than equality.
	constexpr uintptr_t kObjectArraySlack = 0x10;

	if (!MD7::Globals::GArchDecoder)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "InitProcessEvent: No architecture decoder is active!\n");
		return;
	}

	/*
	 * Any UObject inherits ProcessEvent at the same vtable slot, but not every live
	 * object is an equally trustworthy source for it: an Actor or Blueprint-generated
	 * class can carry extra virtuals ahead of the inherited UObject ones on some
	 * engine configurations, and the first object encountered in ObjectArray order is
	 * unpredictable. The candidates below are all native, non-Blueprint classes, so
	 * their CDO's vtable is a reliable stand-in for "the real UObject vtable layout"
	 * without hardcoding an index. More than one is tried because a game may encrypt
	 * or hook whichever the dumper reaches for first.
	 */
	auto GetVTableFromClass = [](const UEClass Class) -> uintptr_t
	{
		if (!Class)
			return 0;

		const UEObject Cdo = Class.GetDefaultObject();
		if (!Cdo)
			return 0;

		const uintptr_t ObjAddr = reinterpret_cast<uintptr_t>(Cdo.GetAddress());
		if (!MD7::Globals::GMemory->IsAddressReadable(ObjAddr))
			return 0;

		const uintptr_t Candidate = MD7::Globals::GMemory->Read<uintptr_t>(ObjAddr);
		return MD7::Globals::GMemory->IsAddressReadable(Candidate, sizeof(void*) * 8) ? Candidate : 0;
	};

	auto GetClassVTable = [&GetVTableFromClass](const char* ClassName) -> uintptr_t
	{
		return GetVTableFromClass(ObjectArray::FindClassFast(ClassName));
	};

	/*
	 * Several sources are tried because a game may encrypt or hook the vtable of the obvious
	 * ones. All of these are native engine classes that exist in every title and are neither
	 * Actor- nor Blueprint-derived, so each carries the plain inherited UObject layout.
	 */
	constexpr const char* VTableCandidates[] = {
	    "Engine",
	    "World",
	    "GameInstance",
	    "Package",
	    "Class",
	    "Object",
	    "Font",
	    "Texture2D",
	    "DataTable",
	    "GameViewportClient",
	};

	std::string VTableSource;
	uintptr_t VTable = 0;

	for (const char* ClassName : VTableCandidates)
	{
		VTable = GetClassVTable(ClassName);
		if (VTable != 0)
		{
			VTableSource = ClassName;
			break;
		}

		MD7::Globals::GLogger.FmtWrite(ELogLevel::Debug, "InitProcessEvent: U{} is not a usable vtable source, trying the next.\n", ClassName);
	}

	/*
	 * Every named candidate can still come back unusable, so as a last resort take any class
	 * that is neither Actor-derived nor Blueprint-generated. ProcessEvent is inherited from
	 * UObject, so it sits at the same slot in all of them.
	 */
	if (VTable == 0)
	{
		for (UEObject Obj : ObjectArray())
		{
			if (!Obj.IsA(EClassCastFlags::Class))
				continue;

			const UEClass AsClass = Obj.Cast<UEClass>();
			if (!AsClass || AsClass.IsType(EClassCastFlags::Actor))
				continue;

			// Blueprint-generated classes carry the "_C" suffix and can place extra
			// virtuals ahead of the inherited UObject ones.
			const std::string ClassName = AsClass.GetName();
			if (ClassName.ends_with("_C"))
				continue;

			VTable = GetVTableFromClass(AsClass);
			if (VTable != 0)
			{
				VTableSource = ClassName + " (scanned)";
				break;
			}
		}
	}

	if (VTable == 0)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "InitProcessEvent: Could not read a usable class vtable from any source!\n");
		return;
	}

	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "InitProcessEvent: Scanning U{} vtable at 0x{:X}.\n", VTableSource, VTable);

	const int64_t ExpUObjectIndex  = MD7::Globals::GOffsets.UObject.Index;
	const int64_t ExpFunctionFlags = MD7::Globals::GOffsets.UFunction.FunctionFlags;
	const int64_t ExpStructSize    = MD7::Globals::GOffsets.UStruct.Size;
	const int64_t ExpParamSize     = MD7::Globals::GOffsets.UFunction.ParamSize;
	const int64_t ExpChildren      = MD7::Globals::GOffsets.UStruct.ChildProperties != -1 ? MD7::Globals::GOffsets.UStruct.ChildProperties : MD7::Globals::GOffsets.UStruct.Children;

	int64_t ExpItemSize       = -1;
	uintptr_t ExpObjectsField = 0;
	if (MD7::Globals::GLayouts.ObjectsLayout)
	{
		if (MD7::Globals::GLayouts.ObjectsLayout->GetType() == EObjectsType::Chunked)
		{
			const FChunkedUObjectArrayLayout* Layout = static_cast<const FChunkedUObjectArrayLayout*>(MD7::Globals::GLayouts.ObjectsLayout.get());
			ExpItemSize                              = Layout->FUObjectItem.Size;
			ExpObjectsField                          = MD7::Globals::GObjects + static_cast<uintptr_t>(Layout->Objects);
		}
		else
		{
			const FFixedUObjectArrayLayout* Layout = static_cast<const FFixedUObjectArrayLayout*>(MD7::Globals::GLayouts.ObjectsLayout.get());
			ExpItemSize                            = Layout->FUObjectItem.Size;
			ExpObjectsField                        = MD7::Globals::GObjects + static_cast<uintptr_t>(Layout->Objects);
		}
	}

	/*
	 * When the object array was reached by dereferencing a static, the code references
	 * that static rather than the array, so its address is an anchor in its own right.
	 */
	const uintptr_t ExpStaticAddr = this->Statics.GObjects != 0 ? MD7::Globals::GMemory->GetUnrealModule().OffsetToAddress(this->Statics.GObjects) : 0;

	/* An exported symbol settles the slot outright, so only its index must be found. */
	const uintptr_t SymbolAddr = MD7::Globals::GMemory->FindUnrealSymbol("_ZN7UObject12ProcessEventEP9UFunctionPv");

	if (SymbolAddr == 0 && ExpUObjectIndex == -1 && ExpFunctionFlags == -1 && ExpStructSize == -1)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "InitProcessEvent: No symbol and no reflected offsets to match against!\n");
		return;
	}

	auto IsNearAnchor = [ExpObjectsField, ExpStaticAddr](uintptr_t Address) -> bool
	{
		if (Address == 0)
			return false;

		auto WithinSlack = [Address](uintptr_t Anchor) -> bool
		{
			if (Anchor == 0)
				return false;

			return Address + kObjectArraySlack >= Anchor && Address <= Anchor + kObjectArraySlack;
		};

		return WithinSlack(MD7::Globals::GObjects) || WithinSlack(ExpObjectsField) || WithinSlack(ExpStaticAddr);
	};

	auto ReferencesObjectArray = [&IsNearAnchor](uintptr_t Address) -> bool
	{
		if (IsNearAnchor(Address))
			return true;

		// The materialized value is frequently the address *of* the global rather than
		// the global itself, so one dereference is also accepted.
		if (!MD7::Globals::GMemory->IsAddressReadable(Address))
			return false;

		return IsNearAnchor(MD7::Globals::GMemory->Read<uintptr_t>(Address));
	};

	// Ten independent signals, matching the upstream reference implementation's `oks[10]`.
	// ParamSize and Children are each referenced twice in a genuine ProcessEvent (once
	// to size the parameter block, once to marshal it), so the second occurrence of
	// either is scored as its own signal rather than folded into the first.
	struct FSignals
	{
		bool bObjectsArray  = false;
		bool bUObjectIndex  = false;
		bool bItemSize      = false;
		bool bFunctionFlag1 = false;
		bool bStructSize    = false;
		bool bParamSize1    = false;
		bool bParamSize2    = false;
		bool bChildren1     = false;
		bool bFunctionFlag2 = false;
		bool bChildren2     = false;

		/* ARM64 only - the instruction shapes below cannot be expressed on ARM32. */
		bool bTestBitBranch = false;
		bool bStorePairs    = false;

		/* ProcessEvent zeroes and fills a parameter frame, so it calls both of these. */
		bool bMemSet  = false;
		bool bMemCopy = false;

		/*
		 * ObjectsArray, UObjectIndex and ItemSize all come from one idiom - the IndexToObject
		 * lookup in the IsUnreachable guard - so counting three looks like counting one thing
		 * thrice. It is deliberately left as three: the real ProcessEvent of two other games
		 * performs that lookup, and folding it into one would cost each of them two points.
		 */
		int32 Count() const
		{
			return static_cast<int32>(bObjectsArray) + static_cast<int32>(bUObjectIndex) + static_cast<int32>(bItemSize) +
			       static_cast<int32>(bFunctionFlag1) + static_cast<int32>(bStructSize) + static_cast<int32>(bParamSize1) +
			       static_cast<int32>(bParamSize2) + static_cast<int32>(bChildren1) + static_cast<int32>(bFunctionFlag2) +
			       static_cast<int32>(bChildren2) + static_cast<int32>(bTestBitBranch) + static_cast<int32>(bStorePairs) +
			       static_cast<int32>(bMemSet) + static_cast<int32>(bMemCopy);
		}

		/*
		 * Only the offsets ProcessEvent is defined by: its walk over the UFunction it was handed.
		 * Used to settle a tie, where the raw count cannot - the object-array trio is excluded
		 * because every virtual that resolves an object from an index earns it, and the two
		 * prologue-shape signals because a great many functions earn those.
		 */
		int32 ReflectionCount() const
		{
			return static_cast<int32>(bFunctionFlag1) + static_cast<int32>(bFunctionFlag2) + static_cast<int32>(bStructSize) +
			       static_cast<int32>(bParamSize1) + static_cast<int32>(bParamSize2) + static_cast<int32>(bChildren1) +
			       static_cast<int32>(bChildren2);
		}

		std::string Describe() const
		{
			return fmt::format("Objs={} Idx={} Item={} Flags1={} Size={} Parms1={} Parms2={} Children1={} Flags2={} Children2={} TestBit={} StorePairs={} MemSet={} MemCopy={}",
			                   bObjectsArray,
			                   bUObjectIndex,
			                   bItemSize,
			                   bFunctionFlag1,
			                   bStructSize,
			                   bParamSize1,
			                   bParamSize2,
			                   bChildren1,
			                   bFunctionFlag2,
			                   bChildren2,
			                   bTestBitBranch,
			                   bStorePairs,
			                   bMemSet,
			                   bMemCopy);
		}
	};

	/*
	 * ProcessEvent zeroes a parameter frame and copies arguments in and out, so it calls the
	 * C memory helpers. Which symbol that is differs by target: ARM64 calls memcpy/memset
	 * directly, ARM32 goes through the EABI helpers instead (and its "set" is really memclr),
	 * and Mach-O keeps the leading underscore plus fortified _chk variants.
	 *
	 * Imports are matched by the slot they are called through rather than by the address inside
	 * it: the slot identifies the import whether or not the loader has bound it yet.
	 */
	std::vector<uintptr_t> MemSetSlots;
	std::vector<uintptr_t> MemCopySlots;
	{
		auto Collect = [](std::vector<uintptr_t>& Out, std::initializer_list<const char*> Names)
		{
			for (const char* Name : Names)
			{
				const uintptr_t Slot = MD7::Globals::GMemory->FindUnrealImportSlot(Name);
				if (Slot != 0)
					Out.push_back(Slot);
			}
		};

		Collect(MemSetSlots,
		        {"memset", "__aeabi_memset", "__aeabi_memset4", "__aeabi_memset8", "__aeabi_memclr", "__aeabi_memclr4", "__aeabi_memclr8", "bzero", "__bzero", "_memset", "___memset_chk", "_bzero", "___bzero"});

		Collect(MemCopySlots,
		        {"memcpy", "__aeabi_memcpy", "__aeabi_memcpy4", "__aeabi_memcpy8", "_memcpy", "___memcpy_chk"});

		MD7::Globals::GLogger.FmtWrite(ELogLevel::Debug, "InitProcessEvent: Resolved {} memset and {} memcpy import slot(s).\n", MemSetSlots.size(), MemCopySlots.size());
	}

	/*
	 * Maps a call target onto the import slot it ends up loading from, or 0 when the target is
	 * an ordinary function. A call never lands on the slot itself: it reaches a stub that loads
	 * from it, and on ARM32 a long-branch veneer sits in front of that stub as well, because the
	 * PLT is routinely further away than a BL can reach.
	 */
	auto ResolveImportSlot = [](uintptr_t Target) -> uintptr_t
	{
		auto Insn = [](uintptr_t At) -> uint32_t
		{
			return MD7::Globals::GMemory->IsAddressReadable(At, sizeof(uint32_t)) ? MD7::Globals::GMemory->Read<uint32_t>(At) : 0;
		};

		if (MD7::Globals::GArchDecoder->Arch() == EArch::Arm64)
		{
			// ADRP x16, page ; LDR x16/x17, [x16, #off]
			const uint32_t Adrp = Insn(Target);
			const uint32_t Ldr  = Insn(Target + 4);
			if ((Adrp & 0x9F00001F) != 0x90000010 || (Ldr & 0xFFC003E0) != 0xF9400200)
				return 0;

			int64_t Imm = static_cast<int64_t>((((Adrp >> 5) & 0x7FFFF) << 2) | ((Adrp >> 29) & 3));
			if (Imm & (1LL << 20))
				Imm -= (1LL << 21);

			return ((Target & ~static_cast<uintptr_t>(0xFFF)) + (Imm << 12)) + ((Ldr >> 10) & 0xFFF) * 8;
		}

		// ARM32: rotate-right encoded immediates throughout.
		auto Expand = [](uint32_t Encoded) -> uint32_t
		{
			const uint32_t Rotate = ((Encoded >> 8) & 0xF) * 2;
			const uint32_t Value  = Encoded & 0xFF;
			return Rotate ? ((Value >> Rotate) | (Value << (32 - Rotate))) : Value;
		};

		uintptr_t Stub = Target;

		// MOVW r12,#lo ; MOVT r12,#hi ; ADD r12,r12,pc ; BX r12
		const uint32_t MovW = Insn(Stub);
		const uint32_t MovT = Insn(Stub + 4);
		if ((MovW & 0x0FF0F000) == 0x0300C000 && (MovT & 0x0FF0F000) == 0x0340C000 && Insn(Stub + 8) == 0xE08CC00F)
		{
			const uint32_t Lo = ((MovW >> 4) & 0xF000) | (MovW & 0xFFF);
			const uint32_t Hi = ((MovT >> 4) & 0xF000) | (MovT & 0xFFF);
			Stub              = static_cast<uintptr_t>(Lo | (Hi << 16)) + (Stub + 8 + 8);
		}

		// ADD r12,pc,#a ; ADD r12,r12,#b ; LDR pc,[r12,#c]!
		const uint32_t Add1 = Insn(Stub);
		const uint32_t Add2 = Insn(Stub + 4);
		const uint32_t Load = Insn(Stub + 8);
		if ((Add1 & 0x0FFFF000) != 0x028FC000 || (Add2 & 0x0FFFF000) != 0x028CC000 || (Load & 0x0FFFF000) != 0x05BCF000)
			return 0;

		return (Stub + 8) + Expand(Add1 & 0xFFF) + Expand(Add2 & 0xFFF) + (Load & 0xFFF);
	};

	/* Why a walk ended and what it saw, so a slot's score can be explained rather than guessed at. */
	struct FScanTrace
	{
		size_t EndCursor        = 0;
		int32 StorePairCount    = 0;
		bool bUnreadable        = false;
		bool bStoppedAtNeighbor = false;
	};

	/*
	 * Decoding goes through MD7::Globals::GArchDecoder, so ARM64 and ARM32 share one walk. On ARM32 an
	 * address can arrive as a literal-pool word instead of an immediate, and whether
	 * that word is the address or a PC-relative displacement is only settled by what
	 * follows, so both readings are tested.
	 */
	auto ScoreFunction = [&](uintptr_t FuncAddr, FScanTrace* OutTrace = nullptr) -> FSignals
	{
		FSignals Signals;
		FScanTrace Trace;

		std::vector<uint8_t> Code(kScanBytes, 0);
		if (!MD7::Globals::GMemory->IsAddressReadable(FuncAddr, kScanBytes) || !MD7::Globals::GMemory->ReadBytes(FuncAddr, Code.data(), Code.size()))
		{
			Trace.bUnreadable = true;
			if (OutTrace)
				*OutTrace = Trace;

			return Signals;
		}

		const int32 RegCount  = MD7::Globals::GArchDecoder->RegisterCount();
		const uint32_t Stride = MD7::Globals::GArchDecoder->InstructionStride();
		const bool bIsArm64   = MD7::Globals::GArchDecoder->Arch() == EArch::Arm64;

		std::vector<uintptr_t> RegValue(static_cast<size_t>(RegCount), 0);
		std::vector<bool> bRegKnown(static_cast<size_t>(RegCount), false);

		bool bSeenReturn = false;

		size_t Cursor = 0;
		while (Cursor + 2 <= Code.size())
		{
			/*
			 * Matched on the raw word, ahead of the decode below: the signed-offset STP is
			 * not a form KittyAsm recognises, so those instructions never produce a
			 * successful decode and would be invisible to any NormalizedInsn-based test.
			 */
			if (bIsArm64 && Cursor + sizeof(uint32_t) <= Code.size())
			{
				uint32_t Word = 0;
				memcpy(&Word, Code.data() + Cursor, sizeof(Word));

				/* TBNZ <reg>, #0x1E, <loc> */
				if ((Word & 0x7F000000u) == 0x37000000u && ((((Word >> 31) & 1u) << 5) | ((Word >> 19) & 0x1Fu)) == 0x1Eu)
					Signals.bTestBitBranch = true;

				/*
				 * STP <Xt1>, <Xt2>, [SP, #imm] - the callee-saved register block. The
				 * pre-indexed form is left out on purpose: it already registers as
				 * EKind::Prologue, so counting it here would score one thing twice.
				 */
				if ((Word & 0xFFC003E0u) == 0xA90003E0u)
					Trace.StorePairCount++;
			}

			NormalizedInsn Insn;
			const bool bDecoded  = MD7::Globals::GArchDecoder->DecodeLocalBytes(Code.data() + Cursor, Code.size() - Cursor, FuncAddr + Cursor, Insn);
			const size_t Advance = Insn.Length ? Insn.Length : (Stride ? Stride : 4);

			if (!bDecoded)
			{
				Cursor += Advance;
				continue;
			}

			/*
			 * A fixed byte window can run past a short function's end into whatever
			 * follows it, and scoring that neighbor's instructions as this slot's own
			 * produces false signals. "A second Prologue" is not a safe boundary: a
			 * real ProcessEvent routinely emits several of them in its own entry
			 * sequence alone (an STP to save callee-saved register pairs, followed by
			 * a separate SUB SP,SP,#N for locals, are both classified as Prologue).
			 * What is reliable is that a fresh Prologue cannot belong to this function
			 * once it has already returned, so the boundary is "Prologue after a
			 * Return", not "the second Prologue".
			 */
			if (Insn.Kind == NormalizedInsn::EKind::Prologue && bSeenReturn)
			{
				Trace.bStoppedAtNeighbor = true;
				break;
			}

			if (Insn.Kind == NormalizedInsn::EKind::Return)
				bSeenReturn = true;

			const bool bValidDest = Insn.Dest >= 0 && Insn.Dest < RegCount;
			const bool bValidBase = Insn.Base >= 0 && Insn.Base < RegCount;

			switch (Insn.Kind)
			{
			case NormalizedInsn::EKind::SetBase:
				if (bValidDest)
				{
					RegValue[Insn.Dest]  = static_cast<uintptr_t>(Insn.Value);
					bRegKnown[Insn.Dest] = true;
					if (Insn.bExactAddress && ReferencesObjectArray(RegValue[Insn.Dest]))
						Signals.bObjectsArray = true;
				}
				break;

			case NormalizedInsn::EKind::AddImm:
				if (bValidDest && bValidBase && bRegKnown[Insn.Base])
				{
					RegValue[Insn.Dest]  = RegValue[Insn.Base] + static_cast<uintptr_t>(Insn.Value);
					bRegKnown[Insn.Dest] = true;
					if (ReferencesObjectArray(RegValue[Insn.Dest]))
						Signals.bObjectsArray = true;
				}
				else if (bValidDest)
				{
					bRegKnown[Insn.Dest] = false;
				}
				break;

			case NormalizedInsn::EKind::LoadLiteral:
				if (bValidDest)
				{
					uintptr_t Word = 0;
					if (MD7::Globals::GMemory->IsAddressReadable(static_cast<uintptr_t>(Insn.Value)))
						Word = MD7::Globals::GMemory->Read<uintptr_t>(static_cast<uintptr_t>(Insn.Value));

					RegValue[Insn.Dest]  = Word;
					bRegKnown[Insn.Dest] = Word != 0;

					if (ReferencesObjectArray(Word) || ReferencesObjectArray(static_cast<uintptr_t>(Insn.Value) + Word))
						Signals.bObjectsArray = true;
				}
				break;

			case NormalizedInsn::EKind::MoveImm:
				if (bValidDest)
				{
					RegValue[Insn.Dest]  = Insn.bComposes ? (RegValue[Insn.Dest] | static_cast<uintptr_t>(Insn.Value)) : static_cast<uintptr_t>(Insn.Value);
					bRegKnown[Insn.Dest] = Insn.bAddressLike || Insn.bComposes;

					if (Insn.bAddressLike && ReferencesObjectArray(RegValue[Insn.Dest]))
						Signals.bObjectsArray = true;
				}

				if (ExpItemSize > 0 && static_cast<int64_t>(Insn.Value) == ExpItemSize)
					Signals.bItemSize = true;
				break;

			case NormalizedInsn::EKind::Load:
			case NormalizedInsn::EKind::Store:
				if (ExpUObjectIndex != -1 && Insn.Offset == ExpUObjectIndex)
					Signals.bUObjectIndex = true;

				// The flags word is read a byte at a time to test individual bits, so each
				// byte is its own signal rather than one range covering the whole word.
				if (ExpFunctionFlags != -1 && Insn.Offset == ExpFunctionFlags + 1)
					Signals.bFunctionFlag1 = true;

				if (ExpFunctionFlags != -1 && Insn.Offset == ExpFunctionFlags + 2)
					Signals.bFunctionFlag2 = true;

				if (ExpStructSize != -1 && Insn.Offset == ExpStructSize)
					Signals.bStructSize = true;

				// ParamSize is read twice - once for memset, once for memcpy - so the
				// second occurrence only counts once the first has already been seen.
				if (ExpParamSize != -1 && Insn.Offset == ExpParamSize)
				{
					if (Signals.bParamSize1)
						Signals.bParamSize2 = true;
					else
						Signals.bParamSize1 = true;
				}

				// Children is walked twice as well, so the same two-hit pattern applies.
				if (ExpChildren != -1 && Insn.Offset == ExpChildren)
				{
					if (Signals.bChildren1)
						Signals.bChildren2 = true;
					else
						Signals.bChildren1 = true;
				}

				/*
				 * A global is reached as ADRP + ADD or, just as often, ADRP + LDR with the
				 * displacement folded into the load. Testing only the ADD form makes the
				 * match depend on which encoding the compiler happened to pick, so the
				 * address this access forms is checked here too.
				 */
				if (bValidBase && bRegKnown[Insn.Base])
				{
					const uintptr_t Accessed = RegValue[Insn.Base] + static_cast<uintptr_t>(Insn.Offset);
					if (ReferencesObjectArray(Accessed))
						Signals.bObjectsArray = true;

					// Carry the loaded word forward so a following ADD that steps to the
					// embedded sub-struct still resolves.
					if (bValidDest && Insn.Kind == NormalizedInsn::EKind::Load && MD7::Globals::GMemory->IsAddressReadable(Accessed))
					{
						RegValue[Insn.Dest]  = MD7::Globals::GMemory->Read<uintptr_t>(Accessed);
						bRegKnown[Insn.Dest] = RegValue[Insn.Dest] != 0;

						if (ReferencesObjectArray(RegValue[Insn.Dest]))
							Signals.bObjectsArray = true;

						if (Insn.bWritesBackBase)
							bRegKnown[Insn.Base] = false;
						break;
					}
				}

				// A write-back form changes the base as a side effect, and a load retires
				// whatever the destination previously held.
				if (Insn.bWritesBackBase && bValidBase)
					bRegKnown[Insn.Base] = false;

				if (bValidDest && Insn.Kind == NormalizedInsn::EKind::Load)
					bRegKnown[Insn.Dest] = false;
				break;

			case NormalizedInsn::EKind::Call:
				if (Insn.Value != 0 && (!MemSetSlots.empty() || !MemCopySlots.empty()))
				{
					const uintptr_t Slot = ResolveImportSlot(static_cast<uintptr_t>(Insn.Value));
					if (Slot != 0)
					{
						if (std::find(MemSetSlots.begin(), MemSetSlots.end(), Slot) != MemSetSlots.end())
							Signals.bMemSet = true;
						else if (std::find(MemCopySlots.begin(), MemCopySlots.end(), Slot) != MemCopySlots.end())
							Signals.bMemCopy = true;
					}
				}

				for (int32 Reg = 0; Reg < RegCount; Reg++)
				{
					if (MD7::Globals::GArchDecoder->CallClobbers(Reg))
						bRegKnown[Reg] = false;
				}
				break;

			case NormalizedInsn::EKind::Return:
				std::fill(bRegKnown.begin(), bRegKnown.end(), false);
				break;

			default:
				if (bValidDest)
					bRegKnown[Insn.Dest] = false;
				break;
			}

			Cursor += Advance;
		}

		Signals.bStorePairs = Trace.StorePairCount >= kMinStorePairs;

		Trace.EndCursor = Cursor;
		if (OutTrace)
			*OutTrace = Trace;

		return Signals;
	};

	const auto UnrealModule = MD7::Globals::GMemory->GetUnrealModule();

	int32 BestIndex    = -1;
	int32 BestScore    = 0;
	uintptr_t BestAddr = 0;
	bool bBySymbol     = false;
	FSignals BestSignals;

	int32 SlotsUnreadable = 0;
	int32 SlotsNotCode    = 0;
	int32 SlotsScored     = 0;
	int32 LastIndex       = -1;

	for (int32 Index = 0; Index < kMaxVTableEntries; Index++)
	{
		LastIndex = Index;

		const uintptr_t SlotAddr = VTable + static_cast<uintptr_t>(Index) * sizeof(void*);

		// A stray non-function slot (RTTI-adjacent data, padding, a transiently
		// unreadable page) does not necessarily mean the vtable has ended, so a bad
		// slot is skipped rather than treated as a stopping point - every index up to
		// kMaxVTableEntries is tried.
		if (!MD7::Globals::GMemory->IsAddressReadable(SlotAddr))
		{
			SlotsUnreadable++;
			continue;
		}

		const uintptr_t FuncAddr = MD7::Globals::GMemory->Read<uintptr_t>(SlotAddr);
		if (!MD7::Globals::GMemory->IsAddressReadable(FuncAddr) || !UnrealModule.Contains(FuncAddr))
		{
			SlotsNotCode++;
			continue;
		}

		if (SymbolAddr != 0 && FuncAddr == SymbolAddr)
		{
			// The symbol already settles the answer. Scoring it anyway costs one walk and
			// reports what a known-correct ProcessEvent actually looks like, which is the only
			// way to tell whether the heuristics would have found it unaided.
			const uintptr_t SymCodeAddr = MD7::Globals::GArchDecoder->Arch() == EArch::Arm32 ? (FuncAddr & ~static_cast<uintptr_t>(1)) : FuncAddr;

			FScanTrace SymTrace;
			BestSignals = ScoreFunction(SymCodeAddr, &SymTrace);
			BestScore   = BestSignals.Count();

			MD7::Globals::GLogger.FmtWrite(ELogLevel::Debug,
			                               "InitProcessEvent: [{:3}] 0x{:X} score={}{} walk={}/0x{:X} ({}) stp={} ({}) <- exported symbol\n",
			                               Index,
			                               SymCodeAddr,
			                               BestScore,
			                               BestScore >= kMinScore ? " >=kMinScore" : "",
			                               SymTrace.EndCursor,
			                               kScanBytes,
			                               SymTrace.bStoppedAtNeighbor ? "stopped at next function" : "reached end of window",
			                               SymTrace.StorePairCount,
			                               BestSignals.Describe());
			BestIndex = Index;
			BestAddr  = FuncAddr;
			bBySymbol = true;
			break;
		}

		/* On ARM32 the low bit selects Thumb state and is not part of the address. */
		const uintptr_t CodeAddr = MD7::Globals::GArchDecoder->Arch() == EArch::Arm32 ? (FuncAddr & ~static_cast<uintptr_t>(1)) : FuncAddr;

		FScanTrace Trace;
		const FSignals Signals = ScoreFunction(CodeAddr, &Trace);
		SlotsScored++;

		if (Trace.bUnreadable)
		{
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Debug,
			                               "InitProcessEvent: [{:3}] 0x{:X} scored 0 - fewer than 0x{:X} readable bytes, not decoded at all\n",
			                               Index,
			                               CodeAddr,
			                               kScanBytes);
		}
		else
		{
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Debug,
			                               "InitProcessEvent: [{:3}] 0x{:X} score={}{} walk={}/0x{:X} ({}) stp={} ({})\n",
			                               Index,
			                               CodeAddr,
			                               Signals.Count(),
			                               Signals.Count() >= kMinScore ? " >=kMinScore" : "",
			                               Trace.EndCursor,
			                               kScanBytes,
			                               Trace.bStoppedAtNeighbor ? "stopped at next function" : "reached end of window",
			                               Trace.StorePairCount,
			                               Signals.Describe());
		}

		/*
		 * A plain "> BestScore" hands every tie to the lowest index, which is how a slot that
		 * merely walks the object array once outranked the real ProcessEvent. On an equal score
		 * the reflection signals decide, since those are what ProcessEvent is defined by.
		 */
		const int32 Score          = Signals.Count();
		const bool bOutrightWinner = Score > BestScore;
		const bool bWinsTie        = Score == BestScore && Score > 0 && Signals.ReflectionCount() > BestSignals.ReflectionCount();

		if (bWinsTie)
		{
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Debug,
			                               "InitProcessEvent: [{:3}] ties slot {} at {} but has more reflection signals ({} vs {}) - taking it\n",
			                               Index,
			                               BestIndex,
			                               Score,
			                               Signals.ReflectionCount(),
			                               BestSignals.ReflectionCount());
		}

		if (bOutrightWinner || bWinsTie)
		{
			BestScore   = Score;
			BestIndex   = Index;
			BestAddr    = FuncAddr;
			BestSignals = Signals;
		}
	}

	// Slots are skipped rather than treated as an end marker, so the counts below say how much
	// of the table was actually code - a table that is mostly "not code" means the vtable itself
	// is suspect, which would explain a wrong index on its own.
	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info,
	                               "InitProcessEvent: Scanned {} of {} VTable slots ({} scored, {} unreadable, {} not code), stopped because {}.\n",
	                               LastIndex + 1,
	                               kMaxVTableEntries,
	                               SlotsScored,
	                               SlotsUnreadable,
	                               SlotsNotCode,
	                               bBySymbol ? "the exported symbol was found" : "every slot up to the cap was scanned");

	if (BestIndex < 0)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "InitProcessEvent: No VTable slot matched ProcessEvent!\n");
		return;
	}

	if (bBySymbol)
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "InitProcessEvent: Resolved by exported symbol at VTable index {}, which scored {} ({}).\n", BestIndex, BestScore, BestSignals.Describe());
	else if (BestScore < kMinScore)
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Warning, "InitProcessEvent: Best slot {} scored only {}/{} ({}) - result may be wrong.\n", BestIndex, BestScore, kMinScore, BestSignals.Describe());
	else
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "InitProcessEvent: VTable index {} scored {} ({})\n", BestIndex, BestScore, BestSignals.Describe());

	this->Statics.PEIndex = BestIndex;

	// Consumers emit this into the SDK as a module-relative offset, and the field is an
	// int32, so an absolute address would both mislead and truncate.
	this->Statics.PEOffset = MD7::Globals::GMemory->GetUnrealModule().AddressToOffset(BestAddr & ~static_cast<uintptr_t>(1));
}

void FInSDKOffsets::Init()
{
	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "Finding ULevel.Actors...\n");
	this->InitLevelActorsOffset();
	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "ULevel.Actors = 0x{:X}\n", (uint32_t)ULevel.Actors);

	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "Finding UDataTable.RowMap...\n");
	this->InitDatatableRowMapOffset();
	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "UDataTable.RowMap = 0x{:X}\n", (uint32_t)UDataTable.RowMap);

	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "Finding GEngine & GWorld Offsets...\n");
	this->InitUEngineAndUWorld();
	if (!MD7::Globals::GSettings.CppGenerator.bForceNoGEngineInSDK)
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "GEngine Offset: 0x{:X}\n", Statics.GEngine);
	if (!MD7::Globals::GSettings.CppGenerator.bForceNoGWorldInSDK)
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "GWorld Offset: 0x{:X}\n", Statics.GWorld);

	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "Finding ProcessEvent...\n");
	this->InitProcessEvent();

	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "ProcessEvent Index: {}\n", Statics.PEIndex);
	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "ProcessEvent Offset: 0x{:X}\n", Statics.PEOffset);

	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "Finding FText Offsets...\n");
	this->InitFText();
	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "FText::SizeOf: 0x{:X}\n", FText.SizeOf);
	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "FText::TextData: 0x{:X}\n", FText.TextData);
	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "FText::InTextDataString: 0x{:X}\n", FText.InTextDataString);
	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "InternalSettings::bUseChar16String: {}\n", InternalSettings::bUseChar16String);

	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "Finding size of WeakObjectProperty...\n");
	this->InitWeakObjectPtrSize();
	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "WeakObjectProperty.SizeOf = 0x{:X}\n", (uint32_t)WeakObjectProperty.SizeOf);

	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "Finding size of DelegateProperty...\n");
	this->InitTDelegateSize();
	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "DelegateProperty.SizeOf = 0x{:X}\n", (uint32_t)DelegateProperty.SizeOf);

	if (InternalSettings::bUseFProperty)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "Finding size of FieldPathProperty...\n");
		this->InitFFieldPathSize();
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "FieldPathProperty.SizeOf = 0x{:X}\n", (uint32_t)FieldPathProperty.SizeOf);
	}

	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "Finding size of MulticastInlineDelegateProperty...\n");
	this->InitTMulticastInlineDelegateSize();
	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "MulticastInlineDelegateProperty.SizeOf = 0x{:X}\n", (uint32_t)MulticastInlineDelegateProperty.SizeOf);
}

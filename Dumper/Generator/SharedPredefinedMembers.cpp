#include "SharedPredefinedMembers.h"

#include <algorithm>

#include "../Settings.h"

#include "../Engine/OffsetFinder/Offsets.h"
#include "../Engine/Unreal/ObjectArray.h"

void InitCorePredefinedMembers(PredefinedMemberLookupMapType& OutMembers)
{
	if (MD7::Globals::GInSDKOffsets.ULevel.Actors != -1)
	{
		UEClass Level = ObjectArray::FindClassFast("Level");

		if (Level == nullptr)
			Level = ObjectArray::FindClassFast("level");

		PredefinedElements& ULevelPredefs = OutMembers[Level.GetIndex()];
		ULevelPredefs.Members =
		    {
		        PredefinedMember{
		            .Comment           = "THIS IS THE ARRAY YOU'RE LOOKING FOR! [NOT AUTO-GENERATED PROPERTY]",
		            .Type              = "class TArray<class AActor*>",
		            .Name              = "Actors",
		            .Offset            = MD7::Globals::GInSDKOffsets.ULevel.Actors,
		            .Size              = sizeof(TArray<int>),
		            .ArrayDim          = 0x1,
		            .Alignment         = alignof(TArray<int>),
		            .bIsStatic         = false,
		            .bIsZeroSizeMember = false,
		            .bIsBitField       = false,
		            .BitIndex          = 0xFF},
		};
	}

	UEClass DataTable = ObjectArray::FindClassFast("DataTable");

	PredefinedElements& UDataTablePredefs = OutMembers[DataTable.GetIndex()];
	UDataTablePredefs.Members =
	    {
	        PredefinedMember{
	            .Comment           = "So, here's a RowMap. Good luck with it.",
	            .Type              = InternalSettings::bUseCompactHashContainers ? "TCompactMap<class FName, uint8*>" : "TMap<class FName, uint8*>",
	            .Name              = "RowMap",
	            .Offset            = MD7::Globals::GInSDKOffsets.UDataTable.RowMap,
	            .Size              = InternalSettings::bUseCompactHashContainers ? static_cast<int32>(sizeof(TArray<int>)) : static_cast<int32>(sizeof(TMap<int, int>)),
	            .ArrayDim          = 0x1,
	            .Alignment         = InternalSettings::bUseCompactHashContainers ? static_cast<int32>(alignof(TArray<int>)) : static_cast<int32>(alignof(TMap<int, int>)),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	};

	PredefinedElements& UObjectPredefs = OutMembers[ObjectArray::FindClassFast("Object").GetIndex()];
	UObjectPredefs.Members =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "void*",
	            .Name              = "VTable",
	            .Offset            = MD7::Globals::GOffsets.UObject.Vft,
	            .Size              = sizeof(void**),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(void**),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "EObjectFlags",
	            .Name              = "Flags",
	            .Offset            = MD7::Globals::GOffsets.UObject.Flags,
	            .Size              = sizeof(EObjectFlags),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(EObjectFlags),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "int32",
	            .Name              = "Index",
	            .Offset            = MD7::Globals::GOffsets.UObject.Index,
	            .Size              = sizeof(int32),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(int32),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "class UClass*",
	            .Name              = "Class",
	            .Offset            = MD7::Globals::GOffsets.UObject.Class,
	            .Size              = sizeof(void*),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(void*),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "class FName",
	            .Name              = "Name",
	            .Offset            = MD7::Globals::GOffsets.UObject.Name,
	            .Size              = MD7::Globals::GOffsets.FName.SizeOf,
	            .ArrayDim          = 0x1,
	            .Alignment         = MD7::Globals::GOffsets.FName.Alignment,
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "class UObject*",
	            .Name              = "Outer",
	            .Offset            = MD7::Globals::GOffsets.UObject.Outer,
	            .Size              = sizeof(void*),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(void*),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	};

	const UEClass UField              = ObjectArray::FindClassFast("Field");
	PredefinedElements& UFieldPredefs = OutMembers[UField.GetIndex()];

	// Starting from UE5.7 UField::Next is reflected and doesn't need to be added manually anymore
	if (!UField.FindMember("Next", EClassCastFlags::ObjectProperty))
	{
		UFieldPredefs.Members.insert(UFieldPredefs.Members.begin(),
		                             PredefinedMember{
		                                 .Comment           = "NOT AUTO-GENERATED PROPERTY",
		                                 .Type              = "class UField*",
		                                 .Name              = "Next",
		                                 .Offset            = MD7::Globals::GOffsets.UField.Next,
		                                 .Size              = sizeof(void*),
		                                 .ArrayDim          = 0x1,
		                                 .Alignment         = alignof(void*),
		                                 .bIsStatic         = false,
		                                 .bIsZeroSizeMember = false,
		                                 .bIsBitField       = false,
		                                 .BitIndex          = 0xFF});
	}

	PredefinedElements& UEnumPredefs = OutMembers[ObjectArray::FindClassFast("Enum").GetIndex()];
	UEnumPredefs.Members =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "class TArray<class TPair<class FName, int64>>",
	            .Name              = "Names",
	            .Offset            = MD7::Globals::GOffsets.UEnum.Names,
	            .Size              = sizeof(TArray<int>),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(TArray<int>),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	};

	UEClass UStruct = ObjectArray::FindClassFast("Struct");

	if (UStruct == nullptr)
		UStruct = ObjectArray::FindClassFast("struct");

	PredefinedElements& UStructPredefs = OutMembers[UStruct.GetIndex()];
	UStructPredefs.Members =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "int16",
	            .Name              = "MinAlignment",
	            .Offset            = MD7::Globals::GOffsets.UStruct.MinAlignment,
	            .Size              = sizeof(int16),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(int16),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "int32",
	            .Name              = "Size",
	            .Offset            = MD7::Globals::GOffsets.UStruct.Size,
	            .Size              = sizeof(int32),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(int32),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	};

	// Starting from UE5.7 UStruct::SuperStruct is reflected and doesn't need to be added manually anymore
	if (!UStruct.FindMember("SuperStruct", EClassCastFlags::ObjectProperty))
	{
		UStructPredefs.Members.insert(UStructPredefs.Members.begin(),
		                              PredefinedMember{
		                                  .Comment           = "NOT AUTO-GENERATED PROPERTY",
		                                  .Type              = "class UStruct*",
		                                  .Name              = "SuperStruct",
		                                  .Offset            = MD7::Globals::GOffsets.UStruct.SuperStruct,
		                                  .Size              = sizeof(void*),
		                                  .ArrayDim          = 0x1,
		                                  .Alignment         = alignof(void*),
		                                  .bIsStatic         = false,
		                                  .bIsZeroSizeMember = false,
		                                  .bIsBitField       = false,
		                                  .BitIndex          = 0xFF});
	}

	// Starting from UE5.7 UStruct::Children is reflected and doesn't need to be added manually anymore
	if (!UStruct.FindMember("Children", EClassCastFlags::ObjectProperty))
	{
		UStructPredefs.Members.insert(UStructPredefs.Members.begin(),
		                              PredefinedMember{
		                                  .Comment           = "NOT AUTO-GENERATED PROPERTY",
		                                  .Type              = "class UField*",
		                                  .Name              = "Children",
		                                  .Offset            = MD7::Globals::GOffsets.UStruct.Children,
		                                  .Size              = sizeof(void*),
		                                  .ArrayDim          = 0x1,
		                                  .Alignment         = alignof(void*),
		                                  .bIsStatic         = false,
		                                  .bIsZeroSizeMember = false,
		                                  .bIsBitField       = false,
		                                  .BitIndex          = 0xFF});
	}
	if (InternalSettings::bUseFProperty)
	{
		UStructPredefs.Members.push_back({.Comment           = "NOT AUTO-GENERATED PROPERTY",
		                                  .Type              = "class FField*",
		                                  .Name              = "ChildProperties",
		                                  .Offset            = MD7::Globals::GOffsets.UStruct.ChildProperties,
		                                  .Size              = sizeof(void*),
		                                  .ArrayDim          = 0x1,
		                                  .Alignment         = alignof(void*),
		                                  .bIsStatic         = false,
		                                  .bIsZeroSizeMember = false,
		                                  .bIsBitField       = false,
		                                  .BitIndex          = 0xFF});
	}

	if (MD7::Globals::GOffsets.UStruct.StructBaseChain != -1)
	{
		// Use packed struct to fix alignment
		UStructPredefs.Members.push_back({.Comment           = "NOT AUTO-GENERATED PROPERTY",
		                                  .Type              = "struct __attribute__((packed)) FStructBaseChainPacked { FStructBaseChainPacked** StructBaseChainArray = nullptr; int32 NumStructBasesInChainMinusOne = 0; }",
		                                  .Name              = "BaseChain",
		                                  .Offset            = MD7::Globals::GOffsets.UStruct.StructBaseChain,
		                                  .Size              = sizeof(void*) + sizeof(int32),
		                                  .ArrayDim          = 0x1,
		                                  .Alignment         = alignof(int32),
		                                  .bIsStatic         = false,
		                                  .bIsZeroSizeMember = false,
		                                  .bIsBitField       = false,
		                                  .BitIndex          = 0xFF});
	}

	PredefinedElements& UFunctionPredefs = OutMembers[ObjectArray::FindClassFast("Function").GetIndex()];
	UFunctionPredefs.Members =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "EFunctionFlags",
	            .Name              = "FunctionFlags",
	            .Offset            = MD7::Globals::GOffsets.UFunction.FunctionFlags,
	            .Size              = sizeof(EFunctionFlags),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(EFunctionFlags),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "void*",
	            .Name              = "ExecFunction",
	            .Offset            = MD7::Globals::GOffsets.UFunction.ExecFunction,
	            .Size              = sizeof(void*),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(void*),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	};

	const UEClass UClass              = ObjectArray::FindClassFast("Class");
	PredefinedElements& UClassPredefs = OutMembers[UClass.GetIndex()];
	UClassPredefs.Members =
	    {
	        PredefinedMember{
	            .Comment           = "NOT AUTO-GENERATED PROPERTY",
	            .Type              = "EClassCastFlags",
	            .Name              = "CastFlags",
	            .Offset            = MD7::Globals::GOffsets.UClass.CastFlags,
	            .Size              = sizeof(EClassCastFlags),
	            .ArrayDim          = 0x1,
	            .Alignment         = alignof(EClassCastFlags),
	            .bIsStatic         = false,
	            .bIsZeroSizeMember = false,
	            .bIsBitField       = false,
	            .BitIndex          = 0xFF},
	};

	// Starting from UE5.7 UClass::ClassDefaultObject is reflected and doesn't need to be added manually anymore
	if (!UClass.FindMember("ClassDefaultObject", EClassCastFlags::ObjectProperty))
	{
		UClassPredefs.Members.insert(UClassPredefs.Members.begin(),
		                             PredefinedMember{
		                                 .Comment           = "NOT AUTO-GENERATED PROPERTY",
		                                 .Type              = "class UObject*",
		                                 .Name              = "ClassDefaultObject",
		                                 .Offset            = MD7::Globals::GOffsets.UClass.ClassDefaultObject,
		                                 .Size              = sizeof(void*),
		                                 .ArrayDim          = 0x1,
		                                 .Alignment         = alignof(void*),
		                                 .bIsStatic         = false,
		                                 .bIsZeroSizeMember = false,
		                                 .bIsBitField       = false,
		                                 .BitIndex          = 0xFF});
	}
}
int32 FindFreeOffset(const std::vector<PredefinedMember>& Properties, int32 Size, int32 Alignment)
{
	std::vector<std::pair<int32, int32>> Ranges;

	for (const auto& Property : Properties)
	{
		if (Property.bIsStatic || Property.bIsZeroSizeMember)
			continue;

		int32 Start = Property.Offset;
		int32 End   = Property.Offset + Property.Size * Property.ArrayDim;

		Ranges.emplace_back(Start, End);
	}

	std::sort(Ranges.begin(), Ranges.end());

	int32 Offset = 0;

	for (const auto& [Start, End] : Ranges)
	{
		// Align candidate offset.
		Offset = (Offset + Alignment - 1) & ~(Alignment - 1);

		// Fits before this member.
		if (Offset + Size <= Start)
			return Offset;

		// Move past this member.
		Offset = std::max(Offset, End);
	}

	// Align the offset after the last member.
	return (Offset + Alignment - 1) & ~(Alignment - 1);
}

int32 GetFFieldVariantSize()
{
	/*
	 * The mask variant is one pointer. Without a mask it is usually the padded { void*, bool },
	 * but a game can store the bare pointer: when the next known field leaves less room than the
	 * padded shape needs, only the bare pointer fits.
	 */
	constexpr int32 PaddedSize = sizeof(void*) * 2;

	if (InternalSettings::bUseMaskForFieldOwner)
		return sizeof(void*);

	if (MD7::Globals::GOffsets.FField.Owner < 0)
		return PaddedSize;

	int32 NextOffset = MD7::Globals::GOffsets.Property.SizeOf;
	for (const int32 Candidate : {MD7::Globals::GOffsets.FField.Class, MD7::Globals::GOffsets.FField.Next, MD7::Globals::GOffsets.FField.Name, MD7::Globals::GOffsets.FField.EditorOnlyMetadata,
	                              MD7::Globals::GOffsets.Property.ArrayDim, MD7::Globals::GOffsets.Property.ElementSize, MD7::Globals::GOffsets.Property.PropertyFlags, MD7::Globals::GOffsets.Property.Offset_Internal})
	{
		if (Candidate > MD7::Globals::GOffsets.FField.Owner && Candidate < NextOffset)
			NextOffset = Candidate;
	}

	return (NextOffset - MD7::Globals::GOffsets.FField.Owner) < PaddedSize ? static_cast<int32>(sizeof(void*)) : PaddedSize;
}

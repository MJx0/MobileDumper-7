#pragma once

#include "PredefinedMembers.h"

/*
 * Initializes predefined members for core engine types shared between CppGenerator and IDAMappingGenerator
 * Registers members for UObject, UField, UEnum, UStruct, UFunction, UClass, ULevel, UDataTable
 */
void InitCorePredefinedMembers(PredefinedMemberLookupMapType& OutMembers);

/// First offset aligned to Alignment where Size bytes fit between the non-static members of Properties.
int32 FindFreeOffset(const std::vector<PredefinedMember>& Properties, int32 Size, int32 Alignment);

/// Size of FField::Owner (an FFieldVariant) on the target.
int32 GetFFieldVariantSize();
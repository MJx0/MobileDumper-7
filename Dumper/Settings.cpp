#include "Settings.h"

#include <vector>

#include "Utils/Logger.h"

#include "Engine/OffsetFinder/Offsets.h"
#include "Engine/Unreal/ObjectArray.h"
#include "Engine/Unreal/UnrealObjects.h"

void InternalSettings::InitWeakObjectPtrSettings()
{
	const UEStruct LoadAsset = ObjectArray::FindObjectFast<UEFunction>("LoadAsset", EClassCastFlags::Function);

	if (!LoadAsset)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "InitWeakObjectPtrSettings: 'LoadAsset' wasn't found, could not determine value for 'bIsWeakObjectPtrWithoutTag'!\n");
		return;
	}

	const UEProperty Asset = LoadAsset.FindMember("Asset", EClassCastFlags::SoftObjectProperty);
	if (!Asset)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "InitWeakObjectPtrSettings: 'Asset' wasn't found, could not determine value for 'bIsWeakObjectPtrWithoutTag'!\n");
		return;
	}

	const UEStruct SoftObjectPath = ObjectArray::FindStructFast("SoftObjectPath");

	// Same size the generator lays TPersistentObjectPtr out with; wider than 8 where object references are obfuscated.
	const int32 SizeOfFWeakObjectPtr = MD7::Globals::GInSDKOffsets.WeakObjectProperty.SizeOf > 0 ? MD7::Globals::GInSDKOffsets.WeakObjectProperty.SizeOf : 0x08;

	// Pre-FSoftObjectPath engines used FStringAssetReference, a plain FString (Data pointer + int32 Num + int32 Max).
	constexpr int32 OldUnrealAssetPtrSize = static_cast<int32>(sizeof(void*) + 2 * sizeof(int32));
	const int32 SizeOfSoftObjectPath      = SoftObjectPath ? SoftObjectPath.GetStructSize() : OldUnrealAssetPtrSize;

	InternalSettings::bIsWeakObjectPtrWithoutTag = Asset.GetSize() <= (SizeOfSoftObjectPath + SizeOfFWeakObjectPtr);
}

void InternalSettings::InitLargeWorldCoordinateSettings()
{
	const UEStruct FVectorStruct = ObjectArray::FindStructFast("Vector");

	if (!FVectorStruct) [[unlikely]]
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Something went horribly wrong, FVector wasn't even found!\n");
		return;
	}

	const UEProperty XProperty = FVectorStruct.FindMember("X");

	if (!XProperty) [[unlikely]]
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Error, "Something went horribly wrong, FVector::X wasn't even found!\n");
		return;
	}

	InternalSettings::bUseLargeWorldCoordinates = XProperty.IsA(EClassCastFlags::DoubleProperty);
}

void InternalSettings::InitObjectPtrPropertySettings()
{
	const UEClass ObjectPtrPropertyClass = ObjectArray::FindClassFast("ObjectPtrProperty");

	if (!ObjectPtrPropertyClass)
	{
		InternalSettings::bIsObjPtrInsteadOfFieldPathProperty = false;
		return;
	}

	InternalSettings::bIsObjPtrInsteadOfFieldPathProperty = ObjectPtrPropertyClass.GetDefaultObject().IsA(EClassCastFlags::FieldPathProperty);
}

void InternalSettings::InitArrayDimSizeSettings()
{
	for (const UEObject Obj : ObjectArray())
	{
		if (!Obj.IsA(EClassCastFlags::Struct))
			continue;

		const UEStruct AsStruct = Obj.Cast<UEStruct>();

		for (const UEProperty Property : AsStruct.GetProperties())
		{
			if (Property.GetArrayDim() >= 0x000F0001)
			{
				InternalSettings::bUseUint8ArrayDim = true;
				return;
			}
		}
	}

	InternalSettings::bUseUint8ArrayDim = false;
}

void InternalSettings::InitHashContainerSettings()
{
	// The reflected size of a map or set tells the layouts apart: the sparse TSet is much larger than a TArray.
	// One engine build has a single hash container layout, so a majority vote tolerates stray samples.
	constexpr int32 kMaxSamples  = 0x40;
	constexpr int32 kMaxReported = 4;

	int32 NumCompact    = 0;
	int32 NumSampled    = 0;
	int32 NumStructs    = 0;
	int32 NumProperties = 0;

	struct FOutlier
	{
		std::string Name;
		int32 Size;
	};
	std::vector<FOutlier> CompactOutliers;
	std::vector<FOutlier> SparseOutliers;

	for (const UEObject Obj : ObjectArray())
	{
		if (NumSampled >= kMaxSamples)
			break;

		if (!Obj.IsA(EClassCastFlags::Struct))
			continue;

		NumStructs++;

		for (const UEProperty Property : Obj.Cast<UEStruct>().GetProperties())
		{
			NumProperties++;

			// IsType matches any of the flags; IsA would require all of them.
			if (!Property.IsType(EClassCastFlags::MapProperty | EClassCastFlags::SetProperty))
				continue;

			const int32 Size    = Property.GetSize();
			const bool bCompact = Size == static_cast<int32>(sizeof(TArray<int>));

			NumSampled++;
			NumCompact += bCompact;

			std::vector<FOutlier>& Outliers = bCompact ? CompactOutliers : SparseOutliers;
			if (Outliers.size() < kMaxReported)
				Outliers.push_back({fmt::format("{}::{} ({})", Obj.GetName(), Property.GetName(), Property.GetPropClassName()), Size});

			if (NumSampled >= kMaxSamples)
				break;
		}
	}

	InternalSettings::bUseCompactHashContainers = NumCompact * 2 > NumSampled;

	MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "InitHashContainerSettings: {}/{} sampled map/set properties are TArray-sized (0x{:X}), from {} properties in {} structs.\n",
	                               NumCompact, NumSampled, sizeof(TArray<int>), NumProperties, NumStructs);

	const std::vector<FOutlier>& Agreeing = InternalSettings::bUseCompactHashContainers ? CompactOutliers : SparseOutliers;
	if (!Agreeing.empty())
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Info, "InitHashContainerSettings:   e.g. {} size 0x{:X}\n", Agreeing.front().Name, Agreeing.front().Size);

	const std::vector<FOutlier>& Disagreeing = InternalSettings::bUseCompactHashContainers ? SparseOutliers : CompactOutliers;
	const int32 NumDisagreeing               = InternalSettings::bUseCompactHashContainers ? NumSampled - NumCompact : NumCompact;

	if (NumDisagreeing > 0)
	{
		MD7::Globals::GLogger.FmtWrite(ELogLevel::Warning, "InitHashContainerSettings: {}/{} sampled map/set properties disagree with the chosen layout.\n", NumDisagreeing, NumSampled);

		for (const FOutlier& Outlier : Disagreeing)
			MD7::Globals::GLogger.FmtWrite(ELogLevel::Warning, "InitHashContainerSettings:   {} size 0x{:X}\n", Outlier.Name, Outlier.Size);
	}
}



#include "AssimpModelSystem.hpp"
#include <HexEngine.Core\Graphics\MaterialLoader.hpp>
#include <HexEngine.Core\GUI\Elements\DragFloat.hpp>
#include <assimp/postprocess.h>
#include <assimp/config.h>
#include <functional>
#include <map>
#include <unordered_map>

namespace
{
	// Assimp's FBX loader, by default, decomposes each joint's transform
	// into a chain of synthetic helper nodes named
	// "<bone>_$AssimpFbx$_Translation" / "_$AssimpFbx$_Rotation" /
	// "_$AssimpFbx$_Scaling" / "_$AssimpFbx$_PreRotation" /
	// "_$AssimpFbx$_PostRotation" - this preserves FBX's per-axis pivot
	// stack losslessly. The catch: animation channels attach to the
	// SYNTHETIC node names, but the engine's bone-name map only knows the
	// real joint names. Result: a subset of joints (the ones that needed
	// pivot decomposition - typically forearm/hand twist bones with non-
	// trivial pre/post rotation in the source rig) stay in bind pose
	// because their animation channels never resolve to a bone index.
	//
	// We KEEP PRESERVE_PIVOTS=true (Assimp's default) - setting it to
	// false makes Assimp drop the animation keys when collapsing the
	// synthetic chain back together. Instead, we post-process the
	// channels ourselves: see CoalesceSyntheticPivotChannels below.
	void ConfigureForFbx(Assimp::Importer& /*importer*/)
	{
		// Intentionally empty. Kept as a hook in case future Assimp flags
		// need to be set on every Importer we create.
	}

	// Renames synthetic FBX-pivot channels onto the real bone they refer
	// to. Each "_$AssimpFbx$_<TRS>" suffix carries one slice of a joint's
	// local TRS, so we copy the keys into the matching slot of the bone's
	// merged channel.
	//
	// Example - for a Mixamo forearm twist authored against the FBX pivot
	// stack, Assimp emits:
	//   mixamorig:LeftForeArm_$AssimpFbx$_Rotation  (rotationKeys)
	//   mixamorig:LeftForeArm_$AssimpFbx$_Scaling   (scaleKeys, if present)
	// Both target the same real bone. After this pass, both have been
	// folded into a single channel named "mixamorig:LeftForeArm".
	//
	// Static-only synthetic nodes (PreRotation / PostRotation / Geometric*
	// / *Pivot / *PivotInverse / *Offset) typically carry no animation
	// keys - their contribution lives in the scene-tree node's
	// mTransformation and is already encoded in the real-bone's
	// nodeTransform via Assimp's chain composition. We drop them.
	void CoalesceSyntheticPivotChannels(HexEngine::Animation& anim)
	{
		static const std::string marker = "_$AssimpFbx$_";

		// Pass 1: bucket channels by real-bone name; keep insertion order
		// stable so the resulting channel list is reproducible.
		std::vector<std::string> realNamesInOrder;
		std::unordered_map<std::string, HexEngine::AnimChannel> bucket;

		auto upsert = [&](const std::string& realName) -> HexEngine::AnimChannel&
		{
			auto it = bucket.find(realName);
			if (it == bucket.end())
			{
				realNamesInOrder.push_back(realName);
				HexEngine::AnimChannel fresh;
				fresh.nodeName = realName;
				it = bucket.emplace(realName, std::move(fresh)).first;
			}
			return it->second;
		};

		for (auto& chan : anim.channels)
		{
			const auto pos = chan.nodeName.find(marker);
			if (pos == std::string::npos)
			{
				// Already a real-bone channel (no synthetic suffix). Take
				// its keys wholesale. If a synthetic sibling also targets
				// this bone, the bucket merge below combines them.
				auto& tgt = upsert(chan.nodeName);
				if (!chan.positionKeys.empty()) tgt.positionKeys = std::move(chan.positionKeys);
				if (!chan.rotationKeys.empty()) tgt.rotationKeys = std::move(chan.rotationKeys);
				if (!chan.scaleKeys.empty())    tgt.scaleKeys    = std::move(chan.scaleKeys);
				continue;
			}

			const std::string realName = chan.nodeName.substr(0, pos);
			const std::string suffix   = chan.nodeName.substr(pos + marker.size());

			// Only Translation / Rotation / Scaling synthetics typically
			// carry animation keys. The other pivot/offset synthetics are
			// static and fold into the scene tree's mTransformation - no
			// need to act on them here.
			if (suffix == "Translation")
			{
				auto& tgt = upsert(realName);
				if (!chan.positionKeys.empty()) tgt.positionKeys = std::move(chan.positionKeys);
			}
			else if (suffix == "Rotation")
			{
				auto& tgt = upsert(realName);
				if (!chan.rotationKeys.empty()) tgt.rotationKeys = std::move(chan.rotationKeys);
			}
			else if (suffix == "Scaling")
			{
				auto& tgt = upsert(realName);
				if (!chan.scaleKeys.empty()) tgt.scaleKeys = std::move(chan.scaleKeys);
			}
			// else: PreRotation / PostRotation / GeometricTranslation /
			// GeometricRotation / GeometricScaling / RotationPivot* /
			// ScalingPivot* / *Offset - static; drop.
		}

		// Pass 2: rebuild anim.channels from the bucket in insertion
		// order. Channel addresses are reset here, so this MUST run
		// BEFORE ProcessNode caches AnimChannel* into _rootNode/children.
		anim.channels.clear();
		anim.channels.reserve(realNamesInOrder.size());
		for (const auto& name : realNamesInOrder)
			anim.channels.push_back(std::move(bucket[name]));
	}
}

#define AI2VEC2(val) math::Vector2(val.x, val.y);
#define AI2VEC3(val) math::Vector3(val.x, val.y, val.z);
#define AI2VEC4(val) math::Vector4(val.x, val.y, val.z, 1.0f);

const uint32_t AssimpImportFlags =
#if 0
//aiProcessPreset_TargetRealtime_Quality |
aiProcess_CalcTangentSpace |
aiProcess_GenSmoothNormals |
//aiProcess_JoinIdenticalVertices         |
//aiProcess_ImproveCacheLocality          |
//aiProcess_LimitBoneWeights              |
//aiProcess_RemoveRedundantMaterials      |
//aiProcess_SplitLargeMeshes              |
aiProcess_Triangulate |
//aiProcess_GenUVCoords                   |
aiProcess_SortByPType |
//aiProcess_FindDegenerates               |
//aiProcess_FindInvalidData               |
aiProcess_PreTransformVertices | // fix for fbx rotation bug?
//aiProcess_FlipUVs | 
aiProcess_FixInfacingNormals | // fix for incorrect nornmals on FBX
//aiProcess_ConvertToLeftHanded

//aiProcess_MakeLeftHanded |
aiProcess_FlipUVs |
//aiProcess_FlipWindingOrder  |

//aiProcess_OptimizeMeshes | aiProcess_OptimizeGraph //| aiProcess_FindInstances
0
#else
aiProcess_CalcTangentSpace | // calculate tangents and bitangents if possible
aiProcess_JoinIdenticalVertices | // join identical vertices/ optimize indexing
//aiProcess_ValidateDataStructure  | // perform a full validation of the loader's output
aiProcess_Triangulate | // Ensure all verticies are triangulated (each 3 vertices are triangle)
aiProcess_FlipUVs | // convert everything to D3D left handed space (by default right-handed, for OpenGL)
//aiProcess_SortByPType | // ?
aiProcess_ImproveCacheLocality | // improve the cache locality of the output vertices
//aiProcess_RemoveRedundantMaterials | // remove redundant materials
//aiProcess_FindDegenerates | // remove degenerated polygons from the import
//aiProcess_FindInvalidData | // detect invalid model data, such as invalid normal vectors
aiProcess_GenUVCoords | // convert spherical, cylindrical, box and planar mapping to proper UVs
aiProcess_TransformUVCoords | // preprocess UV transformations (scaling, translation ...)
//aiProcess_FindInstances | // search for instanced meshes and remove them by references to one master
aiProcess_LimitBoneWeights | // limit bone weights to 4 per vertex
aiProcess_OptimizeMeshes | // join small meshes, if possible;
aiProcess_GenSmoothNormals |
aiProcess_FindInvalidData |

//aiProcess_SplitLargeMeshes |
//aiProcess_PreTransformVertices | // this will drop animations !!

//aiProcess_SplitByBoneCount | // split meshes with too many bones. Necessary for our (limited) hardware skinning shader
//aiProcess_MakeLeftHanded |
0
#endif
;

AssimpModelImporter::AssimpModelImporter()
{
	HexEngine::g_pEnv->GetResourceSystem().RegisterResourceLoader(this);
}

AssimpModelImporter::~AssimpModelImporter()
{
	HexEngine::g_pEnv->GetResourceSystem().UnregisterResourceLoader(this);
}

void AssimpModelImporter::Destroy()
{
}

#include <shlobj.h>

static int32_t CALLBACK BrowseCallbackProc(HWND hwnd, UINT uMsg, LPARAM lParam, LPARAM lpData)
{
	if (uMsg == BFFM_INITIALIZED)
	{
		SendMessage(hwnd, BFFM_SETSELECTION, TRUE, lpData);
	}

	return 0;
};

bool AssimpModelImporter::OnBrowseFolderPath(HexEngine::LineEdit* edit)
{
	wchar_t baseDirectory[MAX_PATH];
	wcscpy_s(baseDirectory, HexEngine::g_pEnv->GetFileSystem().GetBaseDirectory().wstring().c_str());

	BROWSEINFO bi = { 0 };
	bi.lpszTitle = L"Browse for folder...";
	bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
	bi.lpfn = BrowseCallbackProc;
	bi.lParam = (LPARAM)baseDirectory;

	LPITEMIDLIST pidl = SHBrowseForFolder(&bi);

	std::wstring path;

	if (pidl != 0)
	{
		wchar_t tempPath[MAX_PATH];
		//get the name of the folder and put it in path
		SHGetPathFromIDList(pidl, tempPath);

		//free memory used
		IMalloc* imalloc = 0;
		if (SUCCEEDED(SHGetMalloc(&imalloc)))
		{
			imalloc->Free(pidl);
			imalloc->Release();
		}

		path = tempPath;
	}
	else
		return true;

	if (path.length() == 0)
	{
		return true;
	}

	edit->SetValue(path);
	return true;
}

HexEngine::Dialog* AssimpModelImporter::CreateEditorDialog(const std::vector<fs::path>& paths)
{
	const int32_t width = 800;
	const int32_t height = 600;

	HexEngine::Dialog* dlg = new HexEngine::Dialog(
		HexEngine::g_pEnv->GetUIManager().GetRootElement(),
		HexEngine::Point::GetScreenCenterWithOffset(-width / 2, -height / 2),
		HexEngine::Point(width, height),
		paths.size() == 1 ? std::format(L"Importing model: {}", paths[0].filename().wstring()) : std::format(L"Importing {} models", paths.size()));

	dlg->BringToFront();

	auto layout = new HexEngine::ComponentWidget(dlg,
		HexEngine::Point(10, 10),
		HexEngine::Point(dlg->GetSize().x - 20, dlg->GetSize().y - 20),
		L"");

	auto importAnims = new HexEngine::Checkbox(layout, layout->GetNextPos(), HexEngine::Point(200, 20), L"Import animations", &_importOpts.importAnimations);
	// Folder-merge mode for character packs: scans the parent directory for
	// sibling .fbx files after the primary loads and merges their animations
	// onto the primary's AnimationData (each sibling becomes one named clip,
	// using the file stem as the clip name). Intended for Mixamo / RPM /
	// ActorCore / similar layouts where the rigged mesh and animations ship
	// in separate FBX files in the same folder.
	auto mergeSiblings = new HexEngine::Checkbox(layout, layout->GetNextPos(), HexEngine::Point(400, 20), L"Merge sibling .fbx animations into primary", &_importOpts.mergeSiblingAnimations);
	auto createAnims = new HexEngine::Checkbox(layout, layout->GetNextPos(), HexEngine::Point(200, 20), L"Create materials", &_importOpts.tryAndCreateMaterials);
	auto mergeChildMeshes = new HexEngine::Checkbox(layout, layout->GetNextPos(), HexEngine::Point(320, 20), L"Merge child meshes by material", &_importOpts.mergeChildMeshesByMaterial);
	auto renameFiles = new HexEngine::Checkbox(layout, layout->GetNextPos(), HexEngine::Point(200, 20), L"Rename files", &_importOpts.renameFiles);
	auto deleteOriginals = new HexEngine::Checkbox(layout, layout->GetNextPos(), HexEngine::Point(200, 20), L"Delete originals after import", &_importOpts.deleteOriginalsAfterImport);
	auto importScale = new HexEngine::DragFloat(layout, layout->GetNextPos(), HexEngine::Point(320, 20), L"Import Scale", &_importOpts.importScale, 0.01f, 100.0f, 0.01f, 2);

	constexpr int32_t kTexturePathArrayHeight = 240;
	auto array = new HexEngine::ArrayElement<std::wstring>(
		layout,
		layout->GetNextPos(),
		HexEngine::Point(640, kTexturePathArrayHeight),
		L"Texture search paths",
		_importOpts.textureSearchPaths,
		[this](HexEngine::Element* rowRoot, std::wstring& item, int32_t index)
		{
			constexpr int32_t kBrowseButtonWidth = 120;
			constexpr int32_t kSpacing = 6;
			constexpr int32_t kRowControlHeight = 24;
			const int32_t editWidth = std::max(100, rowRoot->GetSize().x - kBrowseButtonWidth - kSpacing);

			auto* pathEdit = new HexEngine::LineEdit(rowRoot, HexEngine::Point(0, 0), HexEngine::Point(editWidth, kRowControlHeight), L"");
			pathEdit->SetDoesCallbackWaitForReturn(false);
			pathEdit->SetValue(item);
			pathEdit->SetOnInputFn([this, index](HexEngine::LineEdit*, const std::wstring& text)
			{
				if (index < 0 || index >= (int32_t)_importOpts.textureSearchPaths.size())
					return;

				_importOpts.textureSearchPaths[index] = text;
			});

			new HexEngine::Button(
				rowRoot,
				HexEngine::Point(editWidth + kSpacing, -1),
				HexEngine::Point(kBrowseButtonWidth, 26),
				L"Browse...",
				[this, pathEdit, index](HexEngine::Button*) -> bool
				{
					if (!OnBrowseFolderPath(pathEdit))
						return false;

					if (index >= 0 && index < (int32_t)_importOpts.textureSearchPaths.size())
					{
						_importOpts.textureSearchPaths[index] = pathEdit->GetValue();
					}

					return true;
				});
		},
		[]() -> std::wstring { return std::wstring(); },
		[](const std::wstring&, int32_t) -> int32_t { return 48; },
		[](const std::wstring&, int32_t index) -> std::wstring
		{
			return L"Path " + std::to_wstring(index + 1);
		});

	auto textureExtension = new HexEngine::LineEdit(layout, layout->GetNextPos(), HexEngine::Point(500, 20), L"Override texture extension");
	textureExtension->SetDoesCallbackWaitForReturn(false);
	textureExtension->SetValue(_importOpts.replaceTextureExtension);
	textureExtension->SetOnInputFn([this](HexEngine::LineEdit*, const std::wstring& text) {
		_importOpts.replaceTextureExtension = text;
		});

	auto texturePrefix = new HexEngine::LineEdit(layout, layout->GetNextPos(), HexEngine::Point(500, 20), L"Texture prefix");
	texturePrefix->SetDoesCallbackWaitForReturn(false);
	texturePrefix->SetValue(_importOpts.texturePrefix);
	texturePrefix->SetOnInputFn([this](HexEngine::LineEdit*, const std::wstring& text) {
		_importOpts.texturePrefix = text;
		});

	auto importModel = [&](std::vector<fs::path> pathsToSearch) -> bool {

		for (auto& path : pathsToSearch)
		{
			auto fileSystem = HexEngine::g_pEnv->GetResourceSystem().FindFileSystemByPath(path);
			auto fullPath = fileSystem->GetLocalAbsoluteDataPath(path);
			LoadResourceFromFile(fullPath, fileSystem, nullptr);
		}


		return true;
		};

	auto import = new HexEngine::Button(layout, layout->GetNextPos(), HexEngine::Point(80, 20), L"Import",
		std::bind(importModel, paths)
	/*std::bind(&AssimpModelImporter::LoadResourceFromFile, this, fileSystem->GetLocalAbsoluteDataPath(path), fileSystem, nullptr)*/);

	return dlg;
}



bool AssimpModelImporter::ImportModel(const fs::path& absolutePath, HexEngine::FileSystem* fileSystem, const HexEngine::ModelImportSettings& settings,
	std::vector<fs::path>& createdMeshes, std::string& error)
{
	if (fileSystem == nullptr)
	{
		error = "no file system for the import";
		return false;
	}

	// Same work as the dialog's Import button, with explicit options; the
	// dialog's own option state is put back afterwards.
	const AssimpImportOptions previous = _importOpts;
	_importOpts.importAnimations = settings.importAnimations;
	_importOpts.tryAndCreateMaterials = settings.createMaterials;
	_importOpts.mergeChildMeshesByMaterial = settings.mergeChildMeshesByMaterial;
	_importOpts.mergeSiblingAnimations = settings.mergeSiblingAnimations;
	_importOpts.importScale = settings.importScale;
	_importOpts.textureSearchPaths = settings.textureSearchPaths;
	_importOpts.deleteOriginalsAfterImport = false;

	auto result = LoadResourceFromFile(absolutePath, fileSystem, nullptr);
	for (auto& created : _createdMeshes)
	{
		fs::path meshPath = created.first;
		createdMeshes.push_back(meshPath.replace_extension(".hmesh"));
	}
	_importOpts = previous;

	if (result == nullptr)
	{
		error = "the model could not be imported (see engine logs)";
		return false;
	}
	return true;
}

std::shared_ptr<HexEngine::IResource> AssimpModelImporter::LoadResourceFromFile(const fs::path& path, HexEngine::FileSystem* fileSystem, const HexEngine::ResourceLoadOptions* options /*= nullptr*/)
{
	if (path.extension() == ".mtl")
		return nullptr;

	Assimp::Importer importer;
	ConfigureForFbx(importer);

	LOG_DEBUG("Loading model '%S'", path.filename().c_str());

	std::wstring str = path;

	std::string newPath;
	std::transform(str.begin(), str.end(), std::back_inserter(newPath), [](wchar_t c) {
		return (char)c;
		});

	const aiScene* modelScene = importer.ReadFile(newPath, AssimpImportFlags);

	if (modelScene == nullptr)
	{
		const char* assimpErrorCStr = importer.GetErrorString();
		const std::string assimpError = assimpErrorCStr != nullptr ? assimpErrorCStr : "";

		// .blend file imports through Assimp's bundled Blender loader break on modern
		// Blender (4.x+) files. Blender restructured mesh data away from the
		// MPoly/MLoop/MEdge layout the loader's DNA table was written against, so
		// pointer types in the file no longer match what the loader expects and
		// BlenderDNA throws "Expected target to be of type `MLoop` but seemingly it
		// is a `MEdge` instead" (or similar). Assimp upstream still hasn't shipped a
		// fix; until they do, the only workable path for users is re-exporting from
		// Blender as a portable interchange format.
		//
		// Emit a clearer, actionable message specifically for .blend failures so the
		// user isn't left guessing what to do with the raw DNA error. Pre-checking
		// the extension means even .blend files that fail for OTHER reasons (e.g. a
		// missing texture path the importer trips on) still get the guidance, which
		// is fine - export-to-FBX is the recommended workflow regardless.
		const auto ext = path.extension().wstring();
		const bool isBlendFile = ext == L".blend" || ext == L".BLEND";
		if (isBlendFile)
		{
			LOG_WARN(
				"Failed to load .blend file '%S': %s. "
				"The bundled Blender importer doesn't fully support modern Blender (4.x+) "
				"meshes where MPoly/MLoop/MEdge were replaced by attribute arrays. "
				"Re-export from Blender as .fbx, .gltf/.glb, or .obj and import that instead.",
				path.filename().c_str(),
				assimpError.c_str());
		}
		else
		{
			LOG_WARN("Failed to load model: %s!", assimpError.c_str());
		}
		return nullptr;
	}

	_createdMeshes.clear();

	_currentPath = path;

	if (modelScene->mMetaData)
	{
		int upAxis = 1;
		modelScene->mMetaData->Get<int>("UpAxis", upAxis);
		int upAxisSign = 1;
		modelScene->mMetaData->Get<int>("UpAxisSign", upAxisSign);

		int frontAxis = 2;
		modelScene->mMetaData->Get<int>("FrontAxis", frontAxis);
		int frontAxisSign = 1;
		modelScene->mMetaData->Get<int>("FrontAxisSign", frontAxisSign);

		int coordAxis = 0;
		modelScene->mMetaData->Get<int>("CoordAxis", coordAxis);
		int coordAxisSign = 1;
		modelScene->mMetaData->Get<int>("CoordAxisSign", coordAxisSign);

		int scaleFactor = 1;
		modelScene->mMetaData->Get<int>("UnitScaleFactor", scaleFactor);

		int originalScaleFactor = 1;
		modelScene->mMetaData->Get<int>("OriginalUnitScaleFactor", originalScaleFactor);



		aiVector3D upVec = upAxis == 0 ? aiVector3D((ai_real)upAxisSign, 0, 0) : upAxis == 1 ? aiVector3D(0, (ai_real)upAxisSign, 0) : aiVector3D(0, 0, (ai_real)upAxisSign);
		aiVector3D forwardVec = frontAxis == 0 ? aiVector3D((ai_real)frontAxisSign, 0, 0) : frontAxis == 1 ? aiVector3D(0, (ai_real)frontAxisSign, 0) : aiVector3D(0, 0, (ai_real)frontAxisSign);
		aiVector3D rightVec = coordAxis == 0 ? aiVector3D((ai_real)coordAxisSign, 0, 0) : coordAxis == 1 ? aiVector3D(0, (ai_real)coordAxisSign, 0) : aiVector3D(0, 0, (ai_real)coordAxisSign);
		aiMatrix4x4 mat(rightVec.x, rightVec.y, rightVec.z, 0.0f,
			upVec.x, upVec.y, upVec.z, 0.0f,
			forwardVec.x, forwardVec.y, forwardVec.z, 0.0f,
			0.0f, 0.0f, 0.0f, 1.0f);

		//modelScene->mRootNode->mTransformation *= mat;
	}

	std::shared_ptr<HexEngine::Model> model = std::shared_ptr<HexEngine::Model>(new HexEngine::Model, HexEngine::ResourceDeleter());

	if (_importOpts.importAnimations)
		ProcessAnimations(model, modelScene);

	// Skinned but clip-less files (character packs that ship a rig with no
	// animations, e.g. Synty's Characters.fbx) used to import as STATIC meshes:
	// the bones and weights were dropped because the animated-mesh path only ran
	// when the scene carried animations. Seed an (empty) AnimationData so such
	// meshes keep their skin and can receive clips later (retarget_animations,
	// the animation editor).
	if (_importOpts.importAnimations && !model->GetAnimationData())
	{
		bool anySkinned = false;
		for (uint32_t i = 0; i < modelScene->mNumMeshes && !anySkinned; ++i)
			anySkinned = modelScene->mMeshes[i] != nullptr && modelScene->mMeshes[i]->mNumBones > 0;
		if (anySkinned)
		{
			auto seed = std::make_shared<HexEngine::AnimationData>();
			seed->_globalInverseTransform = math::Matrix(&modelScene->mRootNode->mTransformation.a1);
			model->SetAnimatioData(seed);
		}
	}

	// Merge sibling-FBX animations into the primary's AnimationData. Run
	// BEFORE ProcessNode so the channel-hierarchy hookup pass (which
	// iterates every animation in lockstep with the primary's node tree)
	// hooks up the appended channels too. Each sibling FBX is opened with
	// its own Assimp::Importer because Importer owns the aiScene and we
	// don't want it freed out from under the channel pointers.
	//
	// Has to also handle the "primary FBX has no animations of its own"
	// case (skeleton-only rig + N animation-only sibling files): lazy-
	// create the AnimationData here when it doesn't exist yet so the
	// appended siblings have somewhere to land.
	std::vector<std::unique_ptr<Assimp::Importer>> _siblingImporterLifetimes;
	if (_importOpts.importAnimations && _importOpts.mergeSiblingAnimations)
	{
		if (!model->GetAnimationData())
		{
			auto seed = std::make_shared<HexEngine::AnimationData>();
			seed->_globalInverseTransform = math::Matrix(&modelScene->mRootNode->mTransformation.a1);
			model->SetAnimatioData(seed);
		}
		auto* animData = model->GetAnimationData().get();

		const fs::path parentDir = path.parent_path();
		std::error_code ec;
		if (fs::is_directory(parentDir, ec))
		{
			for (const auto& entry : fs::directory_iterator(parentDir, ec))
			{
				if (!entry.is_regular_file()) continue;
				const fs::path& sibling = entry.path();
				if (sibling == path) continue; // skip the primary

				// Only treat .fbx siblings as animation sources. .obj /
				// .gltf etc would also work via Assimp but they rarely
				// ship as animation-only files in practice; restrict to
				// .fbx to avoid silently swallowing static-mesh siblings.
				auto ext = sibling.extension().wstring();
				std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
				if (ext != L".fbx") continue;

				auto siblingImporter = std::make_unique<Assimp::Importer>();
				ConfigureForFbx(*siblingImporter);
				std::string siblingPathUtf8;
				{
					std::wstring sw = sibling.wstring();
					std::transform(sw.begin(), sw.end(), std::back_inserter(siblingPathUtf8),
						[](wchar_t c) { return (char)c; });
				}
				const aiScene* siblingScene = siblingImporter->ReadFile(siblingPathUtf8, AssimpImportFlags);
				if (siblingScene == nullptr)
				{
					LOG_WARN("Sibling animation FBX '%S' failed to load: %s. Skipping.",
						sibling.filename().c_str(),
						siblingImporter->GetErrorString());
					continue;
				}
				if (siblingScene->mNumAnimations == 0)
				{
					// Static mesh sibling, or rig-only file. Not an error -
					// just nothing to merge from it.
					continue;
				}

				const std::string nameOverride = sibling.stem().string();
				const uint32_t beforeCount = (uint32_t)animData->_animations.size();
				AppendAnimationsFromScene(animData, siblingScene, nameOverride);
				const uint32_t added = (uint32_t)animData->_animations.size() - beforeCount;
				LOG_INFO("Merged %u animation%s from sibling '%S' as '%s'",
					added, added == 1 ? "" : "s",
					sibling.filename().c_str(),
					nameOverride.c_str());

				// Keep the importer (and thus the aiScene) alive until
				// after ProcessNode runs - the appended AnimChannels'
				// internal data was deep-copied, so this is actually
				// safe to release here, but we hold on as belt-and-
				// braces in case future refactors start aliasing.
				_siblingImporterLifetimes.push_back(std::move(siblingImporter));
			}
		}
	}

	// Sized to the FINAL animation count (primary + merged siblings) so
	// ProcessNode's per-animation parent tracking has a slot for every
	// animation. Falls back to mNumAnimations when no AnimationData exists.
	const size_t totalAnimCount = model->GetAnimationData()
		? model->GetAnimationData()->_animations.size()
		: (size_t)modelScene->mNumAnimations;
	std::vector<HexEngine::AnimChannel*> parents(totalAnimCount);

	// Synthesize static channels for any scene tree node that the current
	// animation doesn't keyframe. Has to run AFTER the merge (so siblings
	// also get full coverage) and BEFORE ProcessNode (so the synthesized
	// channels are present when the hierarchy hookup runs and the channels
	// vector address-stable before any AnimChannel* references are taken).
	// IMPORTANT: reserve each anim.channels to the maximum it could grow to
	// (current_size + scene_node_count). Without the reservation, push_back
	// inside EnsureChannelsCoverSceneTree could reallocate the vector,
	// invalidating addresses we'd later store in `_rootNode` / `children`.
	if (_importOpts.importAnimations && model->GetAnimationData())
	{
		uint32_t sceneNodeCount = 0;
		std::function<void(const aiNode*)> countNodes = [&](const aiNode* n)
		{
			if (!n) return;
			++sceneNodeCount;
			for (uint32_t i = 0; i < n->mNumChildren; ++i)
				countNodes(n->mChildren[i]);
		};
		countNodes(modelScene->mRootNode);

		for (auto& anim : model->GetAnimationData()->_animations)
		{
			anim.channels.reserve(anim.channels.size() + sceneNodeCount);
			EnsureChannelsCoverSceneTree(anim, modelScene->mRootNode);
		}
	}
	bool canMergeChildMeshes = _importOpts.mergeChildMeshesByMaterial && !modelScene->HasAnimations();
	if (canMergeChildMeshes)
	{
		for (uint32_t i = 0; i < modelScene->mNumMeshes; ++i)
		{
			if (modelScene->mMeshes[i] && modelScene->mMeshes[i]->mNumBones > 0)
			{
				canMergeChildMeshes = false;
				LOG_WARN("Skipping merge-child-meshes import option for '%S' because skinned meshes were detected", path.filename().c_str());
				break;
			}
		}
	}

	if (canMergeChildMeshes)
	{
		ProcessMergedStaticMeshes(model, modelScene, fileSystem);
	}
	else
	{
		ProcessNode(model, modelScene->mRootNode, parents, modelScene, fileSystem);
	}

	for (auto& mesh : _createdMeshes)
	{
		mesh.second->Save();

		// rename the file back to .hmesh
		fs::path renamedFile = mesh.first;
		fs::rename(mesh.first, renamedFile.replace_extension(".hmesh"));
	}

	// Update the max lod levels
	for (auto& mesh : model->GetMeshes())
	{
		mesh->SetMaxLodLevel(model->GetMaxLOD());

		mesh->_modelTransform = *(math::Matrix*)&modelScene->mRootNode->mTransformation.a1;
		mesh->_modelTransform = mesh->_modelTransform.Transpose();
	}

	//if (options)
	//{
	//	ModelLoadOptions* modelOpts = (ModelLoadOptions*)options;

	//	if (modelOpts->loadLights == true && modelScene->HasLights())
	//	{
	//		for (int i = 0; i < modelScene->mNumLights; ++i)
	//		{
	//			auto light = modelScene->mLights[i];

	//			switch (light->mType)
	//			{
	//			case aiLightSourceType::aiLightSource_POINT:
	//			{
	//				LOG_DEBUG("Creating a point light from model scene");

	//				auto lightNode = modelScene->mRootNode->FindNode(light->mName);

	//				math::Vector3 lightPos = /*AI2VEC3(light->mPosition) + */math::Vector3(lightNode->mTransformation.a4, lightNode->mTransformation.b4, lightNode->mTransformation.c4);

	//				SpotLight* spotLight = new SpotLight(lightNode->mTransformation.a1 / 10.0f);
	//				spotLight->SetPosition(lightPos);
	//				spotLight->SetDiffuseColour(math::Vector4(light->mColorDiffuse.r, light->mColorDiffuse.g, light->mColorDiffuse.b, 1.0f));

	//				g_pEnv->_sceneManager->GetCurrentScene()->CreateEntity(light->mName, lightPos);
	//				break;
	//			}
	//			}
	//		}
	//	}
	//}

	if (_importOpts.deleteOriginalsAfterImport)
	{
		//fs::remove(path);
	}

	return model;
}

std::shared_ptr<HexEngine::IResource> AssimpModelImporter::LoadResourceFromMemory(const std::vector<uint8_t>& data, const fs::path& relativePath, HexEngine::FileSystem* fileSystem, const HexEngine::ResourceLoadOptions* options)
{
	if (relativePath.extension() == ".mtl")
		return nullptr;

	Assimp::Importer importer;
	ConfigureForFbx(importer);

	_defaultIoSystem = importer.GetIOHandler();

	importer.SetIOHandler(new AssimpIoSystem);

	LOG_DEBUG("Loading model '%S'", relativePath.filename().c_str());

	std::wstring str = relativePath;

	std::string newPath;
	std::transform(str.begin(), str.end(), std::back_inserter(newPath), [](wchar_t c) {
		return (char)c;
		});

	// Assimp's memory-importer needs the extension WITHOUT the dot as a
	// format hint so it can route to the right codec. e.g. ".fbx" -> "fbx".
	std::string hint = relativePath.extension().string();
	if (!hint.empty() && hint.front() == '.')
		hint.erase(0, 1);

	// Was previously calling importer.ReadFile() which only works for assets
	// on disk - that broke the moment LoadResourceFromMemory was called on a
	// model streamed out of an AssetPackage. ReadFileFromMemory takes the
	// bytes + the format hint and does the same thing.
	const aiScene* modelScene = importer.ReadFileFromMemory(
		data.data(),
		data.size(),
		AssimpImportFlags,
		hint.c_str()
	);

	if (modelScene == nullptr)
	{
		LOG_CRIT("Failed to load model: %s!", importer.GetErrorString());
		return nullptr;
	}

	_currentPath = relativePath;

	std::shared_ptr<HexEngine::Model> model = std::shared_ptr<HexEngine::Model>(new HexEngine::Model, HexEngine::ResourceDeleter());
	model->SetPaths(relativePath, fileSystem);

	_createdMeshes.clear();

	/*if (modelScene->mMetaData)
	{
		int upAxis = 1;
		modelScene->mMetaData->Get<int>("UpAxis", upAxis);
		int upAxisSign = 1;
		modelScene->mMetaData->Get<int>("UpAxisSign", upAxisSign);

		int frontAxis = 2;
		modelScene->mMetaData->Get<int>("FrontAxis", frontAxis);
		int frontAxisSign = 1;
		modelScene->mMetaData->Get<int>("FrontAxisSign", frontAxisSign);

		int coordAxis = 0;
		modelScene->mMetaData->Get<int>("CoordAxis", coordAxis);
		int coordAxisSign = 1;
		modelScene->mMetaData->Get<int>("CoordAxisSign", coordAxisSign);



		aiVector3D upVec = upAxis == 0 ? aiVector3D(upAxisSign, 0, 0) : upAxis == 1 ? aiVector3D(0, upAxisSign, 0) : aiVector3D(0, 0, upAxisSign);
		aiVector3D forwardVec = frontAxis == 0 ? aiVector3D(frontAxisSign, 0, 0) : frontAxis == 1 ? aiVector3D(0, frontAxisSign, 0) : aiVector3D(0, 0, frontAxisSign);
		aiVector3D rightVec = coordAxis == 0 ? aiVector3D(coordAxisSign, 0, 0) : coordAxis == 1 ? aiVector3D(0, coordAxisSign, 0) : aiVector3D(0, 0, coordAxisSign);
		aiMatrix4x4 mat(rightVec.x, rightVec.y, rightVec.z, 0.0f,
			upVec.x, upVec.y, upVec.z, 0.0f,
			forwardVec.x, forwardVec.y, forwardVec.z, 0.0f,
			0.0f, 0.0f, 0.0f, 1.0f);

		modelScene->mRootNode->mTransformation *= mat;
	}*/

	ProcessAnimations(model, modelScene);

	std::vector<HexEngine::AnimChannel*> parentAnims(modelScene->mNumAnimations);
	bool canMergeChildMeshes = _importOpts.mergeChildMeshesByMaterial && !modelScene->HasAnimations();
	if (canMergeChildMeshes)
	{
		for (uint32_t i = 0; i < modelScene->mNumMeshes; ++i)
		{
			if (modelScene->mMeshes[i] && modelScene->mMeshes[i]->mNumBones > 0)
			{
				canMergeChildMeshes = false;
				LOG_WARN("Skipping merge-child-meshes import option for '%S' because skinned meshes were detected", relativePath.filename().c_str());
				break;
			}
		}
	}

	if (canMergeChildMeshes)
	{
		ProcessMergedStaticMeshes(model, modelScene, fileSystem);
	}
	else
	{
		ProcessNode(model, modelScene->mRootNode, parentAnims, modelScene, fileSystem);
	}

	/*for (auto& mesh : model->GetMeshes())
	{
		if(model->_animData)
			((AnimatedMesh*)mesh)->_animData = model->_animData;
	}*/
	// Update the max lod levels
	for (auto& mesh : model->GetMeshes())
	{
		mesh->SetMaxLodLevel(model->GetMaxLOD());
	}

	for (auto& mesh : _createdMeshes)
	{
		mesh.second->Save();

		// rename the file back to .hmesh
		fs::path renamedFile = mesh.first;
		fs::rename(mesh.first, renamedFile.replace_extension(".hmesh"));
	}
	//if (options)
	//{
	//	ModelLoadOptions* modelOpts = (ModelLoadOptions*)options;

	//	if (modelOpts->loadLights == true && modelScene->HasLights())
	//	{
	//		for (int i = 0; i < modelScene->mNumLights; ++i)
	//		{
	//			auto light = modelScene->mLights[i];

	//			switch (light->mType)
	//			{
	//			case aiLightSourceType::aiLightSource_POINT:
	//			{
	//				LOG_DEBUG("Creating a point light from model scene");

	//				auto lightNode = modelScene->mRootNode->FindNode(light->mName);

	//				math::Vector3 lightPos = /*AI2VEC3(light->mPosition) + */math::Vector3(lightNode->mTransformation.a4, lightNode->mTransformation.b4, lightNode->mTransformation.c4);

	//				SpotLight* spotLight = new SpotLight(lightNode->mTransformation.a1 / 10.0f);
	//				spotLight->SetPosition(lightPos);
	//				spotLight->SetDiffuseColour(math::Vector4(light->mColorDiffuse.r, light->mColorDiffuse.g, light->mColorDiffuse.b, 1.0f));

	//				g_pEnv->_sceneManager->GetCurrentScene()->CreateEntity(light->mName, lightPos);
	//				break;
	//			}
	//			}
	//		}
	//	}
	//}

	return model;
}

void AssimpModelImporter::ProcessAnimations(std::shared_ptr<HexEngine::Model>& model, const aiScene* scene)
{
	if (!scene->mNumAnimations)
		return;

	auto animData = std::make_shared<HexEngine::AnimationData>();

	// Despite the name this is NOT inverted: it is the scene root's transform,
	// applied once on top of the channel tree (git * global * BoneOffset). The
	// bone offsets live in the file's own space, so this maps the skin into
	// engine space. ProcessNode gives the root channel an identity bind
	// transform so the root isn't applied a second time.
	animData->_globalInverseTransform = math::Matrix(&scene->mRootNode->mTransformation.a1);

	// All per-animation channel copying lives in AppendAnimationsFromScene
	// so the sibling-FBX merge path can reuse exactly the same conversion.
	// Pass the primary scene's root transform so every appended Animation
	// records the right per-anim _globalInverseTransform.
	AppendAnimationsFromScene(animData.get(), scene, /*nameOverride=*/"");

	model->SetAnimatioData(animData);
}

void AssimpModelImporter::AppendAnimationsFromScene(HexEngine::AnimationData* dst, const aiScene* src, const std::string& nameOverride)
{
	if (dst == nullptr || src == nullptr || src->mNumAnimations == 0)
		return;

	// Assimp emits generic sentinel names for animations split out of source
	// DCC tools - Mixamo always reports "mixamo.com", legacy FBX exporters
	// report "Take 001", various Blender exports prefix bones with
	// "Armature|". When merging sibling FBX files, the filename stem is the
	// only meaningful name we have, so substitute it for any sentinel.
	auto isSentinelName = [](const std::string& name)
	{
		if (name.empty())
			return true;
		if (name == "mixamo.com")
			return true;
		if (name.rfind("Take 0", 0) == 0)
			return true;
		if (name.rfind("Armature|", 0) == 0)
			return true;
		return false;
	};

	// Each source scene carries its own root-node coordinate frame; capture it
	// once and stamp every animation pulled from this scene with it. This is
	// what makes Mixamo-style "one rigged mesh + N animation FBX siblings"
	// content play correctly after merging - without it, sibling clips end up
	// inheriting the primary's root transform and the mesh rotates/skews when
	// you select one of them.
	const math::Matrix sceneRootXform = src->mRootNode
		? math::Matrix(&src->mRootNode->mTransformation.a1)
		: math::Matrix::Identity;

	for (auto i = 0u; i < src->mNumAnimations; ++i)
	{
		auto animation = src->mAnimations[i];

		if (!animation)
			continue;

		HexEngine::Animation anim;
		anim.name = animation->mName.data;
		if (!nameOverride.empty() && isSentinelName(anim.name))
		{
			// If the override file produces multiple animations, suffix to
			// keep names unique - otherwise the dropdown widget shows N
			// identical entries.
			anim.name = (src->mNumAnimations > 1)
				? (nameOverride + "_" + std::to_string(i))
				: nameOverride;
		}
		anim.duration = (float)animation->mDuration;
		anim.ticksPerSecond = (float)animation->mTicksPerSecond;
		anim._globalInverseTransform = sceneRootXform;

		for (uint32_t j = 0; j < animation->mNumChannels; ++j)
		{
			HexEngine::AnimChannel chan;
			chan.nodeName = animation->mChannels[j]->mNodeName.data;

			for (uint32_t p = 0; p < animation->mChannels[j]->mNumPositionKeys; ++p)
			{
				auto& key = animation->mChannels[j]->mPositionKeys[p];
				chan.positionKeys.push_back({ key.mTime, math::Vector3(key.mValue.x, key.mValue.y, key.mValue.z) });
			}

			for (uint32_t p = 0; p < animation->mChannels[j]->mNumRotationKeys; ++p)
			{
				auto& key = animation->mChannels[j]->mRotationKeys[p];
				chan.rotationKeys.push_back({ key.mTime, math::Quaternion(key.mValue.x, key.mValue.y, key.mValue.z, key.mValue.w) });
			}

			for (uint32_t p = 0; p < animation->mChannels[j]->mNumScalingKeys; ++p)
			{
				auto& key = animation->mChannels[j]->mScalingKeys[p];
				chan.scaleKeys.push_back({ key.mTime, math::Vector3(key.mValue.x, key.mValue.y, key.mValue.z) });
			}

			anim.channels.push_back(chan);
		}

		// Collapse Assimp's "<bone>_$AssimpFbx$_Translation/Rotation/Scaling"
		// pivot channels onto a single channel per real bone. Must happen
		// BEFORE the appended animation is referenced anywhere (Process-
		// Node hooks AnimChannel* into _rootNode/children later in the
		// pipeline; this pass rewrites anim.channels so all addresses are
		// fresh after it runs).
		CoalesceSyntheticPivotChannels(anim);

		dst->_animations.push_back(std::move(anim));
	}
}

std::vector<std::string> AssimpModelImporter::GetSupportedResourceExtensions()
{
	return { ".obj", ".fbx", ".blend", ".mtl", ".glb", ".gltf", ".max" };
}

std::wstring AssimpModelImporter::GetResourceDirectory() const
{
	return L"Models";
}

void AssimpModelImporter::UnloadResource(HexEngine::IResource* resource)
{
	SAFE_DELETE(resource);
}

void AssimpModelImporter::ProcessMergedStaticMeshes(std::shared_ptr<HexEngine::Model>& model, const aiScene* scene, HexEngine::FileSystem* fileSystem)
{
	struct MeshNodePair
	{
		aiMesh* mesh = nullptr;
		aiNode* node = nullptr;
	};

	std::map<uint32_t, std::vector<MeshNodePair>> materialGroups;

	std::function<void(aiNode*)> gatherNodeMeshes = [&](aiNode* node)
	{
		if (!node)
			return;

		for (uint32_t i = 0; i < node->mNumMeshes; ++i)
		{
			const uint32_t meshIndex = node->mMeshes[i];
			if (meshIndex >= scene->mNumMeshes)
				continue;

			aiMesh* mesh = scene->mMeshes[meshIndex];
			if (!mesh)
				continue;

			materialGroups[mesh->mMaterialIndex].push_back({ mesh, node });
		}

		for (uint32_t i = 0; i < node->mNumChildren; ++i)
		{
			gatherNodeMeshes(node->mChildren[i]);
		}
	};

	gatherNodeMeshes(scene->mRootNode);

	const float importScale = std::clamp(_importOpts.importScale, 0.01f, 100.0f);

	for (const auto& [materialIndex, meshesForMaterial] : materialGroups)
	{
		if (meshesForMaterial.empty())
			continue;

		aiMaterial* material = nullptr;
		if (materialIndex < scene->mNumMaterials)
			material = scene->mMaterials[materialIndex];

		std::string mergedMeshName;
		if (material)
		{
			mergedMeshName = material->GetName().C_Str();
		}
		if (mergedMeshName.empty())
		{
			mergedMeshName = "Material_" + std::to_string(materialIndex);
		}

		mergedMeshName.erase(std::remove(mergedMeshName.begin(), mergedMeshName.end(), ':'));
		mergedMeshName.erase(std::remove(mergedMeshName.begin(), mergedMeshName.end(), '.'));
		std::replace(mergedMeshName.begin(), mergedMeshName.end(), '/', '_');
		std::replace(mergedMeshName.begin(), mergedMeshName.end(), '\\', '_');
		std::replace(mergedMeshName.begin(), mergedMeshName.end(), '|', '_');
		std::replace(mergedMeshName.begin(), mergedMeshName.end(), '?', '_');
		std::replace(mergedMeshName.begin(), mergedMeshName.end(), '*', '_');
		std::replace(mergedMeshName.begin(), mergedMeshName.end(), '<', '_');
		std::replace(mergedMeshName.begin(), mergedMeshName.end(), '>', '_');
		std::replace(mergedMeshName.begin(), mergedMeshName.end(), '"', '_');

		if (mergedMeshName.empty())
		{
			mergedMeshName = "MergedMesh_" + std::to_string(materialIndex);
		}

		auto modelMesh = std::shared_ptr<HexEngine::Mesh>(new HexEngine::Mesh(model, mergedMeshName), HexEngine::ResourceDeleter());

		auto fixedExtensionPath = _currentPath;

		if (_importOpts.renameFiles == false)
			fixedExtensionPath.replace_filename(_currentPath.stem().string());
		else
			fixedExtensionPath.replace_filename(_currentPath.stem().string() + "_" + mergedMeshName);

		fixedExtensionPath.replace_extension(".hmesh_tmp");

		int32_t count = 0;
		while (true)
		{
			bool found = false;

			for (auto& createdMesh : _createdMeshes)
			{
				if (createdMesh.first == fixedExtensionPath)
				{
					fixedExtensionPath.replace_filename(_currentPath.stem().string() + "_" + mergedMeshName + "_" + std::to_string(count));
					fixedExtensionPath.replace_extension(".hmesh_tmp");
					count++;
					found = true;
					break;
				}
			}

			if (!found)
				break;
		}

		modelMesh->SetPaths(fixedExtensionPath, fileSystem);
		modelMesh->SetLoader(HexEngine::g_pEnv->_meshLoader);

		std::vector<math::Vector4> points;
		uint32_t totalFaceCount = 0;

		for (const auto& meshNodePair : meshesForMaterial)
		{
			aiMesh* sourceMesh = meshNodePair.mesh;
			aiNode* sourceNode = meshNodePair.node;
			if (!sourceMesh || !sourceNode)
				continue;

			totalFaceCount += sourceMesh->mNumFaces;

			auto transformation = sourceNode->mTransformation;
			auto parent = sourceNode->mParent;
			while (parent)
			{
				transformation *= parent->mTransformation;
				parent = parent->mParent;
			}

			math::Matrix transmat = *(math::Matrix*)&transformation.a1;
			transmat = transmat.Transpose();

			const HexEngine::MeshIndexFormat indexOffset = static_cast<HexEngine::MeshIndexFormat>(modelMesh->GetNumVertices());

			for (uint32_t i = 0; i < sourceMesh->mNumVertices; ++i)
			{
				HexEngine::MeshVertex vertex;
				const auto vec3 = AI2VEC3(sourceMesh->mVertices[i]);
				vertex._position = math::Vector4(vec3.x, vec3.y, vec3.z, 1.0f);
				vertex._position = math::Vector4::Transform(vertex._position, transmat);
				vertex._position *= importScale;

				points.push_back(vertex._position);

				if (sourceMesh->mTextureCoords[0])
					vertex._texcoord = AI2VEC2(sourceMesh->mTextureCoords[0][i]);

				if (sourceMesh->mTangents != nullptr)
				{
					vertex._tangent = AI2VEC3(sourceMesh->mTangents[i]);
					vertex._bitangent = AI2VEC3(sourceMesh->mBitangents[i]);
					vertex._tangent = math::Vector3::TransformNormal(vertex._tangent, transmat);
					vertex._bitangent = math::Vector3::TransformNormal(vertex._bitangent, transmat);
					vertex._tangent.Normalize();
					vertex._bitangent.Normalize();
				}

				if (sourceMesh->mNormals != nullptr)
				{
					vertex._normal = AI2VEC3(sourceMesh->mNormals[i]);
					vertex._normal = math::Vector3::TransformNormal(vertex._normal, transmat);
					vertex._normal.Normalize();
				}

				modelMesh->AddVertex(vertex);
			}

			for (uint32_t i = 0; i < sourceMesh->mNumFaces; ++i)
			{
				aiFace& face = sourceMesh->mFaces[i];
				for (uint32_t j = 0; j < face.mNumIndices; ++j)
				{
					modelMesh->AddIndex(indexOffset + static_cast<HexEngine::MeshIndexFormat>(face.mIndices[j]));
				}
			}
		}

		if (modelMesh->GetNumVertices() == 0 || modelMesh->GetNumIndices() == 0)
		{
			continue;
		}

		modelMesh->SetNumFaces(totalFaceCount);

		if (!points.empty())
		{
			dx::BoundingBox abb;
			dx::BoundingBox::CreateFromPoints(abb, points.size(), (const math::Vector3*)points.data(), sizeof(math::Vector4));
			modelMesh->SetAABB(abb);

			dx::BoundingOrientedBox obb;
			dx::BoundingOrientedBox::CreateFromBoundingBox(obb, modelMesh->GetAABB());
			modelMesh->SetOBB(obb);
		}

		if (_importOpts.tryAndCreateMaterials && material)
		{
			modelMesh->SetMaterialName(material->GetName().C_Str());
			ProcessMaterial(modelMesh, scene, material, fileSystem);
		}

		model->AddMesh(modelMesh);
		_createdMeshes.push_back({ fixedExtensionPath, modelMesh });
	}
}

void AssimpModelImporter::ProcessNode(std::shared_ptr<HexEngine::Model>& model, aiNode* node, std::vector<HexEngine::AnimChannel*> parentAnims, const aiScene* scene, HexEngine::FileSystem* fileSystem)
{
	if (model->GetAnimationData() && _importOpts.importAnimations)
	{
		int32_t animIdx = 0;

		for (auto& anim : model->GetAnimationData()->_animations)
		{
			bool didFind = false;

			for (auto& chan : anim.channels)
			{
				if (chan.nodeName == node->mName.data)
				{
					didFind = true;

					// The scene root's transform (Assimp's axis / unit conversion, e.g.
					// a 90 deg X rotation for a Z-up FBX) is already carried by
					// _globalInverseTransform, which the evaluator applies ONCE on
					// top of the channel tree (FinalTransformation = git * global *
					// BoneOffset). Keeping it on the root channel too applied it
					// twice - a Z-up skinned FBX rendered rotated 180 deg (upside
					// down). Y-up content (Mixamo, Synty) has an identity root, so
					// this changes nothing for it.
					chan.nodeTransform = node == scene->mRootNode
						? math::Matrix::Identity
						: math::Matrix(&node->mTransformation.a1);

					if (parentAnims[animIdx] != nullptr)
					{
						LOG_DEBUG("Anim%d '%s': Node '%s' became parent to '%s'", animIdx, anim.name.c_str(), parentAnims[animIdx]->nodeName.c_str(), chan.nodeName.c_str());

						parentAnims[animIdx]->children.push_back(&chan);
						parentAnims[animIdx] = &chan;
					}
					else
					{
						anim._rootNode = &chan;
						parentAnims[animIdx] = &chan;

						LOG_DEBUG("Anim%d '%s': Node '%s' became the root", animIdx, anim.name.c_str(), parentAnims[animIdx]->nodeName.c_str());
					}

					//anim.nodeToAnimMap[chan.nodeName] = &chan;
					break;
				}
			}

			if (!didFind)
			{
				bool a = false;
			}
			//break;

			animIdx++;
		}
	}

	/*auto anim = FindAnimChannelFromNodeName(model, node->mName.data);

	if (anim)
	{
		anim->transform = math::Matrix(&node->mTransformation.a1);

		if (parentAnims[0])
		{
			parentAnims[0]->children.push_back(anim);
			parentAnims[0] = anim;
		}
		else
		{
			model->_animData._animations[0]._rootNode = anim;
			parentAnims[0] = anim;
		}

		model->_animData._animations[0].nodeToAnimMap[anim->nodeName] = anim;
	}*/

	/*for (auto& anim : model->_animations)
	{
		for (auto& chan : anim.channels)
		{
			if (chan.nodeName == node->mName.data)
			{
				chan.transform = math::Matrix(&node->mTransformation.a1);

				if (!parentAnim)
				{
					model->_rootNode = &chan;
				}
				else
				{
					parentAnim->children.push_back(&chan);
				}

				auto it = model->_nodeToAnimMap.find(node->mName.data);

				if (it == model->_nodeToAnimMap.end())
				{
					model->_nodeToAnimMap[chan.nodeName] = &chan;
				}
			}
		}
	}*/



	for (uint32_t i = 0; i < node->mNumMeshes; ++i)
	{
		aiMesh* mesh = scene->mMeshes[node->mMeshes[i]];

		// Animated when the file has clips, or when the mesh is skinned and an
		// AnimationData exists for it (seeded above / by sibling merging).
		if (scene->HasAnimations() || (mesh->mNumBones > 0 && model->GetAnimationData() != nullptr))
			ProcessAnimatedMesh(model, mesh, scene, node, fileSystem);
		else
			ProcessMesh(model, mesh, scene, node, fileSystem);
	}

	for (uint32_t i = 0; i < node->mNumChildren; ++i)
	{
		ProcessNode(model, node->mChildren[i], parentAnims, scene, fileSystem);
	}
}

void AssimpModelImporter::EnsureChannelsCoverSceneTree(HexEngine::Animation& anim, const aiNode* node)
{
	if (node == nullptr)
		return;

	const std::string nodeName = node->mName.data;

	bool hasChannel = false;
	for (const auto& chan : anim.channels)
	{
		if (chan.nodeName == nodeName)
		{
			hasChannel = true;
			break;
		}
	}

	if (!hasChannel)
	{
		// Synthetic / static channel - empty key arrays signal to
		// SkeletalAnimationComponent::ReadNodeHierarchy that it should
		// use the channel's nodeTransform directly (the bone's bind-pose
		// transform, populated by ProcessNode when it matches the
		// channel against this scene node). The channel still
		// participates in the parent / child hookup so the
		// GlobalTransformation walk visits every bone in order.
		HexEngine::AnimChannel chan;
		chan.nodeName = nodeName;
		anim.channels.push_back(std::move(chan));
	}

	for (uint32_t i = 0; i < node->mNumChildren; ++i)
		EnsureChannelsCoverSceneTree(anim, node->mChildren[i]);
}

HexEngine::AnimChannel* AssimpModelImporter::FindAnimChannelFromNodeName(std::shared_ptr<HexEngine::Model>& model, const std::string& nodeName)
{
	for (auto& anim : model->GetAnimationData()->_animations)
	{
		for (auto& chan : anim.channels)
		{
			if (chan.nodeName == nodeName)
			{
				return &chan;
			}
		}
	}
	return nullptr;
}

std::shared_ptr<HexEngine::Mesh> AssimpModelImporter::ProcessMesh(std::shared_ptr<HexEngine::Model>& model, aiMesh* mesh, const aiScene* scene, aiNode* node, HexEngine::FileSystem* fileSystem)
{
	const float importScale = std::clamp(_importOpts.importScale, 0.01f, 100.0f);
	std::string meshName = mesh->mName.C_Str();

	meshName.erase(std::remove(meshName.begin(), meshName.end(), ':'));

	auto findStringToChar = [](std::string s, char c)
		{

		};

	// Fix for bad mesh names e.g. "Paris_Street_4.Paris_Street_4.Paris_Street_4.Paris_Street_4.Paris_Street_4.Paris_Street_4.Paris_Street_4.Paris_Street_4.Paris_Street_4" etc
	while (true)
	{
		if (auto p = meshName.find('.'); p != meshName.npos)
		{
			std::string first = meshName.substr(0, p);
			std::string second = meshName.substr(p + 1);

			auto p2 = second.find('.');

			if (p2 != meshName.npos)
			{
				auto secondSplit = second.substr(0, p2);

				if (secondSplit == first)
				{
					meshName.erase(0, p+1);
				}
				else
					break;
			}
			else
			{
				if(second == first)
					meshName = first;

				break;
			}
		}
		else
			break;
	}
		
	meshName.erase(std::remove(meshName.begin(), meshName.end(), '.'));

	// if the mesh name is the same as the model name, try and use the material as the unique name instead
	if (_currentPath.stem().string() == meshName)
	{
		auto material = scene->mMaterials[mesh->mMaterialIndex];

		if (material)
		{
			meshName = material->GetName().C_Str();
		}
	}

	/*if (_importOpts.renameFiles)
	{
		meshName.append("_");
		meshName.append(std::to_string(mesh->mNumVertices));
		meshName.append("_");
		meshName.append(std::to_string(mesh->mNumFaces));
	}*/

	// Pre-calculate needed vertices and indices
	//
	std::shared_ptr<HexEngine::Mesh> modelMesh = std::shared_ptr<HexEngine::Mesh>(new HexEngine::Mesh(model, meshName), HexEngine::ResourceDeleter());

	auto fixedExtensionPath = _currentPath;

	if (_importOpts.renameFiles == false)
		fixedExtensionPath.replace_filename(_currentPath.stem().string());
	else
	{
		auto currentFileName = _currentPath.stem().filename().string();

		std::transform(meshName.begin(), meshName.end(), meshName.begin(), ::tolower);
		std::transform(currentFileName.begin(), currentFileName.end(), currentFileName.begin(), ::tolower);
		if (meshName != currentFileName)
		{
			fixedExtensionPath.replace_filename(_currentPath.stem().string() + "_" + meshName);
		}
		else
		{
			bool a = false;
		}
	}

	// we give it a temporary file extension to stop the file change notifier picking it up whilst its still being written to
	fixedExtensionPath.replace_extension(".hmesh_tmp");

	int32_t count = 0;
	while (true)
	{
		bool found = false;

		for (auto& createdMesh : _createdMeshes)
		{
			if (createdMesh.first == fixedExtensionPath)
			{
				fixedExtensionPath.replace_filename(_currentPath.stem().string() + "_" + meshName + "_" + std::to_string(count));
				fixedExtensionPath.replace_extension(".hmesh_tmp");
				count++;
				found = true;
				break;
			}
		}

		if (!found)
			break;
	}

	

	//modelMesh->AddRef();
	modelMesh->SetPaths(fixedExtensionPath, fileSystem);
	modelMesh->SetLoader(HexEngine::g_pEnv->_meshLoader);
	modelMesh->SetNumFaces(mesh->mNumFaces);

	uint32_t totalIndices = 0;
	uint32_t totalVertices = mesh->mNumVertices;

	model->AddMesh(modelMesh);

	for (auto i = 0U; i < mesh->mNumFaces; ++i)
	{
		totalIndices += mesh->mFaces[i].mNumIndices;
	}

	LOG_DEBUG("Mesh '%s' has %d vertices and %d indices", mesh->mName.C_Str(), totalVertices, totalIndices);

	// calculate transformation
	auto transformation = node->mTransformation;

	auto parent = node->mParent;
	while (parent)
	{
		transformation *= parent->mTransformation;
		parent = parent->mParent;
	}

	math::Matrix transmat = *(math::Matrix*)&transformation.a1;
	transmat = transmat.Transpose();
	const bool applyNodeTransform = mesh->mNumBones == 0;

	std::vector<math::Vector4> points;

	for (auto i = 0U; i < mesh->mNumVertices; ++i)
	{
		HexEngine::MeshVertex vertex;

		const auto vec3 = AI2VEC3(mesh->mVertices[i]);

		vertex._position = math::Vector4(vec3.x, vec3.y, vec3.z, 1.0f);

		if (applyNodeTransform)
		{
			vertex._position = math::Vector4::Transform(vertex._position, transmat);
		}
		vertex._position *= importScale;

		points.push_back(vertex._position);

		if (mesh->mTextureCoords[0])
		{
			vertex._texcoord = AI2VEC2(mesh->mTextureCoords[0][i]);
		}

		// set up the tangent and bitangents
		if (mesh->mTangents != nullptr)
		{
			vertex._tangent = AI2VEC3(mesh->mTangents[i]);
			vertex._bitangent = AI2VEC3(mesh->mBitangents[i]);

			if (applyNodeTransform)
			{
				vertex._tangent = math::Vector3::TransformNormal(vertex._tangent, transmat);
				vertex._bitangent = math::Vector3::TransformNormal(vertex._bitangent, transmat);
				vertex._tangent.Normalize();
				vertex._bitangent.Normalize();
			}
		}

		if (mesh->mNormals != nullptr)
		{
			vertex._normal = AI2VEC3(mesh->mNormals[i]);

			if (applyNodeTransform)
			{
				vertex._normal = math::Vector3::TransformNormal(vertex._normal, transmat);
				vertex._normal.Normalize();
			}
		}

		modelMesh->AddVertex(vertex);
	}

	for (uint32_t i = 0; i < mesh->mNumFaces; ++i)
	{
		aiFace& face = mesh->mFaces[i];

		for (uint32_t j = 0; j < face.mNumIndices; ++j)
		{
			const auto index = face.mIndices[j];

			modelMesh->AddIndex((HexEngine::MeshIndexFormat)index);
		}
	}

	// Construct the bounding boxes
	dx::BoundingBox abb;
	dx::BoundingBox::CreateFromPoints(abb, points.size(), (const math::Vector3*)points.data(), sizeof(math::Vector4));
	modelMesh->SetAABB(abb);

	dx::BoundingOrientedBox obb;
	dx::BoundingOrientedBox::CreateFromBoundingBox(obb, modelMesh->GetAABB());
	modelMesh->SetOBB(obb);

	if (_importOpts.tryAndCreateMaterials && mesh->mMaterialIndex >= 0)
	{
		auto material = scene->mMaterials[mesh->mMaterialIndex];

		if (material)
		{
			modelMesh->SetMaterialName(material->GetName().C_Str());
			ProcessMaterial(modelMesh, scene, material, fileSystem);
		}
	}

	_createdMeshes.push_back({ fixedExtensionPath , modelMesh });

	//modelMesh->Save();

	//_createdMeshes.push_back({ fixedExtensionPath , modelMesh });

	//// rename the file back to .hmesh
	//fs::path renamedFile = fixedExtensionPath;
	//fs::rename(fixedExtensionPath, renamedFile.replace_extension(".hmesh"));

	return modelMesh;
}

#if 1
std::shared_ptr<HexEngine::AnimatedMesh> AssimpModelImporter::ProcessAnimatedMesh(std::shared_ptr<HexEngine::Model>& model, aiMesh* mesh, const aiScene* scene, aiNode* node, HexEngine::FileSystem* fileSystem)
{
	const float importScale = std::clamp(_importOpts.importScale, 0.01f, 100.0f);
	std::string meshName = mesh->mName.C_Str();

	meshName.erase(std::remove(meshName.begin(), meshName.end(), ':'));
	meshName.erase(std::remove(meshName.begin(), meshName.end(), '.'));

	/*if (_importOpts.renameFiles)
	{
		meshName.append("_");
		meshName.append(std::to_string(mesh->mNumVertices));
		meshName.append("_");
		meshName.append(std::to_string(mesh->mNumFaces));
	}*/

	// Pre-calculate needed vertices and indices
	//
	std::shared_ptr<HexEngine::AnimatedMesh> modelMesh = std::shared_ptr<HexEngine::AnimatedMesh>(new HexEngine::AnimatedMesh(model, meshName), HexEngine::ResourceDeleter());

	auto fixedExtensionPath = _currentPath;

	// set the animation data
	modelMesh->SetAnimationData(model->GetAnimationData());

	if (_importOpts.renameFiles == false)
		fixedExtensionPath.replace_filename(_currentPath.stem().string());
	else
		fixedExtensionPath.replace_filename(_currentPath.stem().string() + "_" + meshName);

	fixedExtensionPath.replace_extension(".hmesh_tmp");

	//modelMesh->AddRef();
	modelMesh->SetPaths(fixedExtensionPath, fileSystem);
	modelMesh->SetLoader(HexEngine::g_pEnv->_meshLoader);
	modelMesh->SetNumFaces(mesh->mNumFaces);

	// set the root transformation for this node
	modelMesh->SetRootTransformation(math::Matrix(&node->mTransformation.a1));

	uint32_t totalIndices = 0;
	uint32_t totalVertices = mesh->mNumVertices;

	LOG_DEBUG("Mesh '%s' has %d vertices", mesh->mName.C_Str(), totalVertices);

	for (auto i = 0U; i < mesh->mNumFaces; ++i)
	{
		totalIndices += mesh->mFaces[i].mNumIndices;
	}

	// calculate transformation
	auto transformation = node->mTransformation;

	auto parent = node->mParent;
	while (parent)
	{
		transformation *= parent->mTransformation;
		parent = parent->mParent;
	}

	math::Matrix transmat = *(math::Matrix*)&transformation.a1;
	transmat = transmat.Transpose();
	const bool applyNodeTransform = mesh->mNumBones == 0;

	std::vector<math::Vector4> points;

	for (auto i = 0U; i < mesh->mNumVertices; ++i)
	{
		HexEngine::AnimatedMeshVertex vertex;

		vertex._position = AI2VEC4(mesh->mVertices[i]);
		if (applyNodeTransform)
		{
			vertex._position = math::Vector4::Transform(vertex._position, transmat);
		}
		vertex._position *= importScale;

		points.push_back(vertex._position);

		if (mesh->mTextureCoords[0])
		{
			vertex._texcoord = AI2VEC2(mesh->mTextureCoords[0][i]);
		}

		// set up the tangent and bitangents
		if (mesh->mTangents != nullptr)
		{
			vertex._tangent = AI2VEC3(mesh->mTangents[i]);
			vertex._bitangent = AI2VEC3(mesh->mBitangents[i]);

			if (applyNodeTransform)
			{
				vertex._tangent = math::Vector3::TransformNormal(vertex._tangent, transmat);
				vertex._bitangent = math::Vector3::TransformNormal(vertex._bitangent, transmat);
				vertex._tangent.Normalize();
				vertex._bitangent.Normalize();
			}
		}

		if (mesh->mNormals != nullptr)
		{
			vertex._normal = AI2VEC3(mesh->mNormals[i]);

			if (applyNodeTransform)
			{
				vertex._normal = math::Vector3::TransformNormal(vertex._normal, transmat);
				vertex._normal.Normalize();
			}
		}


		modelMesh->AddVertex(vertex);
	}

	// Construct the bounding boxes
	dx::BoundingBox abb;
	dx::BoundingBox::CreateFromPoints(abb, points.size(), (const math::Vector3*)points.data(), sizeof(math::Vector4));
	modelMesh->SetAABB(abb);

	dx::BoundingOrientedBox obb;
	dx::BoundingOrientedBox::CreateFromBoundingBox(obb, abb);
	modelMesh->SetOBB(obb);

	HexEngine::AnimatedMesh::BoneNameMap boneMap;
	HexEngine::AnimatedMesh::BoneInfoArray boneInfo;

	auto& vertices = modelMesh->GetVertices();

	// Load the bones
	for (uint32_t i = 0; i < mesh->mNumBones; i++)
	{
		uint32_t BoneIndex = 0;
		std::string BoneName(mesh->mBones[i]->mName.data);

		auto it = boneMap.find(BoneName);

		if (it == boneMap.end()) {
			// Allocate an index for a new bone
			BoneIndex = boneMap.size();

			HexEngine::BoneInfo bi;
			bi.BoneOffset = math::Matrix(&mesh->mBones[i]->mOffsetMatrix.a1);
			boneInfo[i] = bi;

			boneMap[BoneName] = BoneIndex;
		}
		else {
			BoneIndex = it->second;
		}

		for (uint32_t j = 0; j < mesh->mBones[i]->mNumWeights; j++)
		{
			uint32_t VertexID = mesh->mBones[i]->mWeights[j].mVertexId;
			float Weight = mesh->mBones[i]->mWeights[j].mWeight;

			vertices[VertexID].AddBoneData(BoneIndex, Weight);
		}
	}

	// Normalise each vertex's (up to four) skin weights. Some packs ship weights
	// that don't sum to 1 (Synty's Characters.fbx); vertex-shader skinning hides it
	// behind the perspective divide but the GPU-skinning compute pass doesn't.
	for (auto& vertex : vertices)
	{
		auto& w = const_cast<HexEngine::AnimatedMeshVertex&>(vertex)._boneWeights;
		const float sum = w.x + w.y + w.z + w.w;
		if (sum > 1e-6f && std::abs(sum - 1.0f) > 1e-4f)
			w = w / sum;
	}

	modelMesh->SetBoneMap(mesh->mNumBones, boneMap, boneInfo);

	for (uint32_t i = 0; i < mesh->mNumFaces; ++i)
	{
		aiFace& face = mesh->mFaces[i];

		for (uint32_t j = 0; j < face.mNumIndices; ++j)
		{
			modelMesh->AddIndex((uint32_t)face.mIndices[j]);
		}
	}

	if (_importOpts.tryAndCreateMaterials && mesh->mMaterialIndex >= 0)
	{
		auto material = scene->mMaterials[mesh->mMaterialIndex];

		if (material)
		{
			modelMesh->SetMaterialName(material->GetName().C_Str());
			ProcessMaterial(dynamic_pointer_cast<HexEngine::Mesh>(modelMesh), scene, material, fileSystem);
		}
	}

	_createdMeshes.push_back({ fixedExtensionPath , modelMesh });

	//modelMesh->Save();

	//_createdMeshes.push_back({ fixedExtensionPath , modelMesh });

	//// rename the file back to .hmesh
	//fs::path renamedFile = fixedExtensionPath;
	//fs::rename(fixedExtensionPath, renamedFile.replace_extension(".hmesh"));

	return modelMesh;
}
#endif

#if 1
void AssimpModelImporter::ProcessMaterial(std::shared_ptr<HexEngine::Mesh> mesh, const aiScene* scene, aiMaterial* material, HexEngine::FileSystem* fileSystem)
{
	std::string matName = material->GetName().C_Str();

	std::replace(matName.begin(), matName.end(), ':', '_');
	std::replace(matName.begin(), matName.end(), '.', '_');

	matName.append(".hmat");

	auto existingMaterial = HexEngine::g_pEnv->_materialLoader->FindMaterialByName(matName);

	if (existingMaterial)
	{
		mesh->SetMaterial(existingMaterial);
		return;
	}

	std::shared_ptr<HexEngine::Material> mat = std::shared_ptr<HexEngine::Material>(new HexEngine::Material);

	mat->SetPaths(_currentPath.parent_path() / matName, fileSystem);
	mat->SetName(matName);
	mat->SetLoader(HexEngine::g_pEnv->_materialLoader);
	mesh->SetMaterial(mat);

	HexEngine::MaterialProperties& props = mat->_properties;

	for (aiTextureType i = (aiTextureType)0; i < aiTextureType_UNKNOWN; i = (aiTextureType)((int)i + 1))
	{
		if (auto count = material->GetTextureCount(i); count > 0)
		{
			aiString str;
			material->GetTexture(i, 0, &str);

			LOG_DEBUG("Material has a texture type %d: %s", i, str.C_Str())
		}
	}

	// Set up some standard shaders
	mat->SetStandardShader(HexEngine::IShader::Create("EngineData.Shaders/Default.hcs"));
	mat->SetShadowMapShader(HexEngine::IShader::Create("EngineData.Shaders/ShadowMapGeometry.hcs"));

	if (material->GetTextureCount(aiTextureType_DIFFUSE) > 0)
	{
		mat->SetTexture(HexEngine::MaterialTexture::Albedo, LoadTexture(mesh, aiTextureType_DIFFUSE, scene, material, fileSystem));
	}
	else if (material->GetTextureCount(aiTextureType_BASE_COLOR) > 0)
	{
		mat->SetTexture(HexEngine::MaterialTexture::Albedo, LoadTexture(mesh, aiTextureType_BASE_COLOR, scene, material, fileSystem));
	}
	else
	{
		mat->SetTexture(HexEngine::MaterialTexture::Albedo, HexEngine::ITexture2D::GetDefaultTexture());
	}

	if (material->GetTextureCount(aiTextureType_HEIGHT) > 0)
	{
		mat->SetTexture(HexEngine::MaterialTexture::Normal, LoadTexture(mesh, aiTextureType_HEIGHT, scene, material, fileSystem));
	}
	else if (material->GetTextureCount(aiTextureType_NORMALS) > 0)
	{
		mat->SetTexture(HexEngine::MaterialTexture::Normal, LoadTexture(mesh, aiTextureType_NORMALS, scene, material, fileSystem));
	}

	if (material->GetTextureCount(aiTextureType_SPECULAR) > 0)
	{
		mat->SetTexture(HexEngine::MaterialTexture::Roughness, LoadTexture(mesh, aiTextureType_SPECULAR, scene, material, fileSystem));
	}
	else if (material->GetTextureCount(aiTextureType_SHININESS) > 0)
	{
		mat->SetTexture(HexEngine::MaterialTexture::Roughness, LoadTexture(mesh, aiTextureType_SHININESS, scene, material, fileSystem));
	}

	if (material->GetTextureCount(aiTextureType_DISPLACEMENT) > 0)
	{
		mat->SetTexture(HexEngine::MaterialTexture::Height, LoadTexture(mesh, aiTextureType_DISPLACEMENT, scene, material, fileSystem));
	}

	if (material->GetTextureCount(aiTextureType_EMISSIVE) > 0)
	{
		mat->SetTexture(HexEngine::MaterialTexture::Emission, LoadTexture(mesh, aiTextureType_EMISSIVE, scene, material, fileSystem));
	}

	if (material->GetTextureCount(aiTextureType_AMBIENT_OCCLUSION) > 0)
	{
		mat->SetTexture(HexEngine::MaterialTexture::AmbientOcclusion, LoadTexture(mesh, aiTextureType_AMBIENT_OCCLUSION, scene, material, fileSystem));
	}


	// aiTextureType_DIFFUSE_ROUGHNESS

	float opacity = 1.0f;
	material->Get(AI_MATKEY_OPACITY, opacity);

	float transparency = 0.0f;
	material->Get(AI_MATKEY_TRANSPARENCYFACTOR, transparency);

	/*auto opacityMask = LoadTexture(mesh, aiTextureType_OPACITY, scene, material); opacityMask != nullptr*/
	if (material->GetTextureCount(aiTextureType_OPACITY) > 0 || opacity < 1.0f/* || transparency > 0.0f*/)
	{
		LOG_DEBUG("Material '%s' has transparency %.3f %.3f", material->GetName().C_Str(), opacity, transparency);
		mat->SetTexture(HexEngine::MaterialTexture::Opacity, LoadTexture(mesh, aiTextureType_OPACITY, scene, material, fileSystem));
		//props.hasTransparency = 1;
	}

	aiColor3D emissiveColour;
	material->Get(AI_MATKEY_COLOR_EMISSIVE, emissiveColour);

	//material->Get(AI_MATKEY_SHININESS, props.shininess);

	//if (props.shininess == 0.0f)
	//	props.shininess = 1.0f;

	//aiColor3D specularColour;
	//material->Get(AI_MATKEY_COLOR_SPECULAR, specularColour);

	//props.specularColour = math::Vector4(specularColour.r, specularColour.g, specularColour.b, 1.0f);
	props.emissiveColour = math::Vector4(emissiveColour.r, emissiveColour.g, emissiveColour.b, emissiveColour.IsBlack() ? 0.0f : 1.0f);


	//float shininessStrength;
	//material->Get(AI_MATKEY_SHININESS_STRENGTH, props.shininessStrength);

	aiColor3D diffuseColour;
	material->Get(AI_MATKEY_COLOR_DIFFUSE, diffuseColour);

	// only set a diffuse colour if it has no texture, otherwise it will alter the appearance of the texture
	//if(auto tex = newMaterial->GetTexture(MaterialTexture::Diffuse); tex == nullptr || tex == ITexture2D::GetDefaultTexture())
	//	props.diffuseColour = math::Vector4(diffuseColour.r, diffuseColour.g, diffuseColour.b, opacity);

	//LOG_DEBUG("Material '%s' shininess = %f, shininessStrength = %f", material->GetName().C_Str(), props.shininess, props.shininessStrength);

	//aiGetMaterialColor(material, AI_MATKEY_COLOR_EMISSIVE, 
	for (uint32_t i = 0; i < material->mNumProperties; ++i)
	{
		LOG_DEBUG("Material '%s' has property '%s' with type %d",
			material->GetName().C_Str(), material->mProperties[i]->mKey.C_Str(), material->mProperties[i]->mType);
	}

	mat->Save();
}
#endif

std::shared_ptr<HexEngine::ITexture2D> AssimpModelImporter::LoadTexture(std::shared_ptr<HexEngine::Mesh>& mesh, const aiTextureType type, const aiScene* scene, const aiMaterial* material, HexEngine::FileSystem* fileSystem)
{
	auto GetTextureType = [](const aiScene* scene, const aiString& str) {

		std::string textypeteststr = str.C_Str();

		if (textypeteststr == "*0" || textypeteststr == "*1" || textypeteststr == "*2" || textypeteststr == "*3" || textypeteststr == "*4" || textypeteststr == "*5")
		{
			if (scene->mTextures[0]->mHeight == 0)
			{
				return 1; // embedded compressed
			}
			else
			{
				return 2; // embedded non-compressed
			}
		}
		if (textypeteststr.find('.') != std::string::npos)
		{
			return 0;
		}

		return 0;
		};

	int textureType = -1;

	if (auto count = material->GetTextureCount(type); count > 0)
	{
		aiString str;
		material->GetTexture(type, 0, &str);

		std::string path = str.C_Str();
		for (char& c : path)
		{
			if (c == '\\')
				c = '/';
		}

		LOG_DEBUG("Texture '%s' has %d textures!", path.c_str(), count);

		if (textureType == -1)
			textureType = GetTextureType(scene, str);

		if (path[0] == '/')
			path.erase(0, 1);

		std::vector<fs::path> pathCandidates;
		pathCandidates.reserve(_importOpts.textureSearchPaths.size() + 1);

		fs::path textureFileName = fs::path(path).filename();

		if (_importOpts.texturePrefix.length() > 0)
		{
			// prepend the prefix if it doesn't already exist
			if(textureFileName.wstring().find(_importOpts.texturePrefix) != 0)
				textureFileName = fs::path(_importOpts.texturePrefix + textureFileName.wstring());
		}
		for (const auto& searchPath : _importOpts.textureSearchPaths)
		{
			if (searchPath.empty())
				continue;

			fs::path candidate = fs::path(searchPath) / textureFileName;
			if (_importOpts.replaceTextureExtension.length() > 0)
			{
				candidate.replace_extension(_importOpts.replaceTextureExtension);
			}

			pathCandidates.push_back(candidate);
		}

		fs::path defaultCandidate = mesh->GetRelativePath().parent_path() / fs::path(path);
		if (_importOpts.replaceTextureExtension.length() > 0)
		{
			defaultCandidate.replace_extension(_importOpts.replaceTextureExtension);
		}
		pathCandidates.push_back(defaultCandidate);

		fs::path selectedPath = pathCandidates.front();
		for (const auto& candidate : pathCandidates)
		{
			fs::path absoluteCandidate = candidate;
			if (!absoluteCandidate.is_absolute())
			{
				absoluteCandidate = fileSystem->GetLocalAbsoluteDataPath(candidate);
			}

			if (fileSystem->DoesAbsolutePathExist(absoluteCandidate))
			{
				selectedPath = candidate;
				break;
			}
		}

		fs::path fsPath = selectedPath;
		if (!selectedPath.is_absolute())
		{
			fsPath = fileSystem->GetRelativeResourcePath(selectedPath);
		}
		else
		{
			std::error_code relPathError;
			const fs::path relativeToData = fs::relative(selectedPath, fileSystem->GetDataDirectory(), relPathError);
			if (!relPathError && !relativeToData.empty() && relativeToData.native()[0] != '.')
			{
				fsPath = fileSystem->GetRelativeResourcePath(relativeToData);
			}
		}

		const fs::path normalizedFsPath = fs::path(fsPath.generic_string());
		auto texture = HexEngine::ITexture2D::Create(normalizedFsPath);

		if (!texture)
		{
			LOG_WARN("*** Mesh texture load failed for: %s", selectedPath.string().c_str());
		}
		else
		{
			LOG_INFO("*** Mesh texture succeeded for: %s", selectedPath.string().c_str());
		}

		return texture;
	}

	return nullptr;
}

// IOSystem
bool AssimpIoSystem::Exists(const char* pFile) const
{
	return HexEngine::g_pEnv->GetResourceSystem().DoesResourceExistAsAsset(pFile);
}

AssimpIoStream* AssimpIoSystem::Open(const char* pFile, const char* pMode)
{
	return new AssimpIoStream(pFile, pMode);
}

void AssimpIoSystem::Close(Assimp::IOStream* pFile)
{
	delete pFile;
}

// IOStream
AssimpIoStream::AssimpIoStream(const char* pFile, const char* pMode)
{
	_path = pFile;
	_readOffset = 0;

	HexEngine::FileSystem* assetSystem = HexEngine::g_pEnv->GetResourceSystem().FindAssetFileSystemForAsset(_path);

	if (!assetSystem)
		return;

	assetSystem->GetFileData(_path, _fileData);
}

size_t AssimpIoStream::Read(void* pvBuffer, size_t pSize, size_t pCount)
{
	if (_readOffset >= _fileData.size())
		return 0;

	memcpy(pvBuffer, _fileData.data() + _readOffset, pCount * pSize);

	return pCount * pSize;
}

size_t AssimpIoStream::Write(const void* pvBuffer, size_t pSize, size_t pCount)
{
	return 0;
}

aiReturn AssimpIoStream::Seek(size_t pOffset, aiOrigin pOrigin)
{
	switch (pOrigin)
	{
	case aiOrigin::aiOrigin_SET:
		_readOffset = pOffset;
		break;

	case aiOrigin::aiOrigin_CUR:
		_readOffset += pOffset;
		break;

	case aiOrigin::aiOrigin_END:
		_readOffset = _fileData.size();
		break;
	}

	if (_readOffset >= _fileData.size())
		return aiReturn::aiReturn_OUTOFMEMORY;

	return aiReturn::aiReturn_SUCCESS;
}

size_t AssimpIoStream::Tell() const
{
	return _readOffset;
}

size_t AssimpIoStream::FileSize() const
{
	return _fileData.size();
}

void AssimpIoStream::Flush()
{

}

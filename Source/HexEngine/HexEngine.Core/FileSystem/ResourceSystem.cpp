

#include "ResourceSystem.hpp"
#include "../HexEngine.hpp"
#include <algorithm>
#include <cwctype>
#include <fstream>

namespace
{
	fs::path NormalizeAbsoluteResourcePath(const fs::path& input)
	{
		if (input.empty())
			return {};

		fs::path normalized = input.lexically_normal().make_preferred();
#ifdef _WIN32
		std::wstring lower = normalized.wstring();
		std::transform(lower.begin(), lower.end(), lower.begin(),
			[](wchar_t c) { return static_cast<wchar_t>(::towlower(c)); });
		return fs::path(lower);
#else
		return normalized;
#endif
	}
}

namespace HexEngine
{
	void ResourceDeleter::operator()(IResource* p) const
	{
		// After the environment is destroyed there is no resource system left
		// to unload through: a shared_ptr that outlives it (the launcher's
		// static game-data package, released by the CRT's atexit handlers)
		// crashed every quit here on a null g_pEnv. The process is exiting,
		// so leave it to the OS - deleting it could touch a freed renderer.
		if (g_pEnv == nullptr)
			return;
		g_pEnv->GetResourceSystem().UnloadResource(p);
	}

	void ResourceSystem::Create()
	{
		for (auto i = 0; i < MaxAsyncResourceLoaders; ++i)
			_jobThread[i] = std::thread(std::bind(&ResourceSystem::JobLoader, this));
	}

	void ResourceSystem::Destroy()
	{
		// Wake every worker blocked in WaitPop so they exit promptly instead of
		// waiting out a poll interval.
		_jobQueue.Shutdown();

		for(auto i = 0; i < MaxAsyncResourceLoaders; ++i)
			if (_jobThread[i].joinable())
				_jobThread[i].join();

		for (auto&& resource : _loadedResources)
		{
			LOG_DEBUG("** WARNING ** Unloaded resource: '%S' RefCount = %d", resource.first.c_str(), resource.second.use_count());
		}

		_loadedResourcesByAbsolute.clear();
	}

	void ResourceSystem::AddFileSystem(FileSystem* fileSystem)
	{
		// Idempotent. AssetPackage::Create adds itself, and several callers
		// (Game3DEnvironment::Create, WinMain MountGameData, GameIntegrator
		// runtime mount) ALSO add the same package as their env's
		// _fileSystem via a second AddFileSystem call. Without this guard
		// the same package landed in _fileSystems twice, causing path
		// resolution to iterate it twice (returning the same resource
		// pointer from two different "branches" of the search, doubling
		// refcounts on lookup, and showing up as two "EngineData" entries
		// in any filesystem-listing UI). Dedup by pointer at the source.
		//
		// Locked: LoadResource iterates _fileSystems under _lock, and project open
		// loads its scenes on a worker thread while the game's runtime file system
		// is mounted - an unlocked push_back reallocated the vector mid-iteration
		// (crash in FileSystem::GetRelativeResourcePath on a freed element).
		std::unique_lock lock(_lock);
		if (std::find(_fileSystems.begin(), _fileSystems.end(), fileSystem) != _fileSystems.end())
			return;
		_fileSystems.push_back(fileSystem);
	}

	void ResourceSystem::RemoveFileSystem(FileSystem* fileSystem)
	{
		std::unique_lock lock(_lock);
		// erase(remove(...), end): the single-iterator erase was UB when the file
		// system wasn't registered (it erased end()).
		_fileSystems.erase(std::remove(_fileSystems.begin(), _fileSystems.end(), fileSystem), _fileSystems.end());
	}

	void ResourceSystem::RegisterResourceLoader(IResourceLoader* loader)
	{
		_resourceLoaders.push_back(loader);
	}

	void ResourceSystem::UnregisterResourceLoader(IResourceLoader* loader)
	{
		_resourceLoaders.erase(std::remove(_resourceLoaders.begin(), _resourceLoaders.end(), loader), _resourceLoaders.end());
	}

	IResourceLoader* ResourceSystem::FindResourceLoaderForExtension(const std::string& extension)
	{
		std::string lowerExtension = extension;
		std::transform(lowerExtension.begin(), lowerExtension.end(), lowerExtension.begin(), ::tolower);

		for (auto&& loader : _resourceLoaders)
		{
			auto supportedExtensions = loader->GetSupportedResourceExtensions();

			if (std::find(supportedExtensions.begin(), supportedExtensions.end(), lowerExtension) != supportedExtensions.end())
				return loader;
		}

		return nullptr;
	}

	void ResourceSystem::Update()
	{
		// Swap the pending list out under the lock, then fire callbacks with the
		// lock released. A callback is arbitrary user code (it may queue further
		// async loads, or run for a while) - holding the lock across it would
		// needlessly block the worker threads that push completed loads, and any
		// exception it throws can no longer leave the mutex locked (RAII).
		std::list<std::pair<std::shared_ptr<IResource>, ResourceLoadedFn>> pending;
		{
			std::lock_guard<std::mutex> lock(_resourceLoadedCallbackLock);
			pending.swap(_asyncLoadedForCallback);
		}

		for (auto& item : pending)
		{
			if (item.second)
				item.second(item.first);
		}
	}

	void ResourceSystem::JobLoader()
	{
		// Block until a job arrives (or the queue is shut down) - no polling.
		AsyncJob job;
		while (_jobQueue.WaitPop(job))
		{
			auto resource = LoadResource(job.first);

			std::lock_guard<std::mutex> lock(_resourceLoadedCallbackLock);
			_asyncLoadedForCallback.push_back({ resource, std::move(job.second) });
		}
	}

	bool ResourceSystem::DoesResourceExistAsAsset(const fs::path& path)
	{
		std::unique_lock lock(_lock);
		for (auto& fs : _fileSystems)
		{
			if (fs->IsAsset() == false)
				continue;

			if (fs->DoesAbsolutePathExist(path) == true)
			{
				return true;
			}
		}
		return false;
	}

	FileSystem* ResourceSystem::FindAssetFileSystemForAsset(const fs::path& path)
	{
		std::unique_lock lock(_lock);
		for (auto& fs : _fileSystems)
		{
			if (fs->IsAsset() == false)
				continue;

			if (fs->DoesAbsolutePathExist(path) == true)
			{
				return fs;
			}
		}
		return nullptr;
	}

	FileSystem* ResourceSystem::FindFileSystemByPath(const fs::path& path)
	{
		std::unique_lock lock(_lock);
		for (auto& fs : _fileSystems)
		{
			if (auto p = path.wstring().find('.'); p != std::string::npos)
			{
				if (fs->GetName() == path.wstring().substr(0, p))
					return fs;
			}
			else
			{
				auto rel = fs::relative(path, fs->GetBaseDirectory());

				if (!rel.empty() && rel.native()[0] != '.')
					return fs;

				rel = fs::relative(fs->GetName(), path);

				if (!rel.empty() && rel.native()[0] != '.')
					return fs;
			}
		}
		return nullptr;
	}

	bool ResourceSystem::ReadFileData(const fs::path& path, std::vector<uint8_t>& outData)
	{
		outData.clear();
		if (path.empty())
			return false;

		auto readDisk = [&outData](const fs::path& p) -> bool
		{
			std::error_code ec;
			if (!fs::is_regular_file(p, ec) || ec)
				return false;
			std::ifstream in(p, std::ios::binary | std::ios::ate);
			if (!in)
				return false;
			const std::streamsize size = in.tellg();
			if (size <= 0)
				return false;
			in.seekg(0);
			outData.resize((size_t)size);
			in.read(reinterpret_cast<char*>(outData.data()), size);
			return (bool)in;
		};

		if (path.is_absolute())
			return readDisk(path);
		if (readDisk(path))	// working-directory relative (what std::ifstream callers relied on)
			return true;

		// Optional "<FileSystemName>." prefix: the dot must come before the first
		// separator, or it is just the file extension.
		const std::wstring pathStr = path.wstring();
		const auto firstSep = pathStr.find_first_of(L"\\/");
		const auto dot = pathStr.find(L'.');
		const bool hasFsPrefix = dot != std::wstring::npos && (firstSep == std::wstring::npos || dot < firstSep);
		const std::wstring fsName = hasFsPrefix ? pathStr.substr(0, dot) : std::wstring();
		const fs::path localPath = fs::path(hasFsPrefix ? pathStr.substr(dot + 1) : pathStr).lexically_normal();

		std::vector<FileSystem*> fileSystems;
		{
			std::unique_lock lock(_lock);
			fileSystems = _fileSystems;
		}

		// Loose disk folders first (an edited file beats a stale package copy),
		// then the packages.
		for (int pass = 0; pass < 2; ++pass)
		{
			for (auto* fileSystem : fileSystems)
			{
				if (fileSystem == nullptr || fileSystem->IsAsset() != (pass == 1))
					continue;
				if (hasFsPrefix && fileSystem->GetName() != fsName)
					continue;

				const fs::path resolved = fileSystem->GetLocalAbsoluteDataPath(localPath);
				if (pass == 0)
				{
					if (readDisk(resolved))
						return true;
				}
				else if (fileSystem->DoesAbsolutePathExist(resolved))
				{
					fileSystem->GetFileData(resolved, outData);
					if (!outData.empty())
						return true;
				}
			}
		}
		outData.clear();
		return false;
	}

	FileSystem* ResourceSystem::FindFileSystemByName(const std::wstring& name)
	{
		std::unique_lock lock(_lock);
		for (auto& fs : _fileSystems)
		{
			if(fs->GetName() == name)
				return fs;
		}
		return nullptr;
	}

	std::shared_ptr<IResource> ResourceSystem::LoadResource(const fs::path& localPath, const ResourceLoadOptions* options /*= nullptr*/)
	{
		std::unique_lock lock(_lock);

		auto tryGetLoadedByKey = [this](const fs::path& key) -> std::shared_ptr<IResource>
		{
			if (key.empty())
				return nullptr;

			auto it = _loadedResources.find(key);
			if (it == _loadedResources.end())
				return nullptr;

			auto loaded = it->second.lock();
			if (!loaded)
			{
				_loadedResources.erase(it);
				return nullptr;
			}

			return loaded;
		};

		auto tryGetLoadedByAbsolute = [this](const fs::path& absolutePath) -> std::shared_ptr<IResource>
		{
			if (!absolutePath.is_absolute())
				return nullptr;

			const fs::path absoluteKey = NormalizeAbsoluteResourcePath(absolutePath);
			auto it = _loadedResourcesByAbsolute.find(absoluteKey);
			if (it == _loadedResourcesByAbsolute.end())
				return nullptr;

			auto loaded = it->second.lock();
			if (!loaded)
			{
				_loadedResourcesByAbsolute.erase(it);
				return nullptr;
			}

			return loaded;
		};

		if (auto loaded = tryGetLoadedByKey(localPath); loaded != nullptr)
			return loaded;

		if (localPath.is_absolute())
		{
			if (auto loaded = tryGetLoadedByAbsolute(localPath); loaded != nullptr)
				return loaded;
		}

		std::shared_ptr<IResource> resource = nullptr;

		for (auto& fs : _fileSystems)
		{
			fs::path trueLocalPath = localPath;

			
			// Deal with absolute file paths first
			if (trueLocalPath.is_absolute())
			{
				std::error_code ec;
				trueLocalPath = fs::relative(trueLocalPath, fs->GetDataDirectory(), ec);

				if (ec || trueLocalPath.empty())
					continue;

				trueLocalPath = trueLocalPath.lexically_normal();

				// do a second check for the loaded resource, as the local path might be correct now
				const fs::path fsPath = fs->GetRelativeResourcePath(trueLocalPath.wstring());
				if (auto loaded = tryGetLoadedByKey(fsPath); loaded != nullptr)
					return loaded;

				if (auto loaded = tryGetLoadedByKey(trueLocalPath); loaded != nullptr)
					return loaded;
			}
			else
			{
				// The path is relative; it may carry a virtual-FS prefix like
				// "EngineData.Materials/Main.hmat" or be a plain in-FS path
				// like "Textures/Universe/foo.png".
				//
				// The convention: an FS prefix is only valid when the dot
				// separating it from the rest appears BEFORE the first path
				// separator. find_first_of('.') alone matches the file
				// extension's dot for any plain path (e.g. ".png"), causing
				// every plain path to be treated as having an invalid FS
				// prefix and getting skipped on every file system - assets
				// referenced by their relative path (which is the common
				// case for textures stored on materials) would silently
				// fail to load. Restrict the dot search to the segment
				// before the first \ or / so plain paths fall through to
				// the normal resolution against this FS.
				const std::wstring pathStr = trueLocalPath.wstring();
				const auto firstSep = pathStr.find_first_of(L"\\/");
				const auto dotInPrefix = pathStr.find_first_of(L'.');

				if (dotInPrefix != std::wstring::npos && (firstSep == std::wstring::npos || dotInPrefix < firstSep))
				{
					const std::wstring virtualFsName = pathStr.substr(0, dotInPrefix);

					if (virtualFsName == fs->GetName())
					{
						trueLocalPath = pathStr.substr(dotInPrefix + 1);
					}
					else
						continue;
				}
				// else: no FS prefix - fall through and let the rest of the
				// loop body try to resolve trueLocalPath verbatim against
				// the current file system.

				// non-prefixed relative path may still map to an already-loaded resource via fs-relative key
				const fs::path fsPath = fs->GetRelativeResourcePath(trueLocalPath.wstring());
				if (auto loaded = tryGetLoadedByKey(fsPath); loaded != nullptr)
					return loaded;

				if (auto loaded = tryGetLoadedByKey(trueLocalPath); loaded != nullptr)
					return loaded;
			}

			LOG_INFO("Loading resource '%S' at file system data directory '%s'", trueLocalPath.c_str(), fs->GetDataDirectory().string().c_str());

			// else it has not been loaded, so load it!
			auto fullPath = fs->GetLocalAbsoluteDataPath(trueLocalPath);

			if (auto loaded = tryGetLoadedByAbsolute(fullPath); loaded != nullptr)
				return loaded;

			if (fs->DoesAbsolutePathExist(fullPath) == false)
			{
				LOG_WARN("Cannot load resource '%s' because the path does not exist", fullPath.string().c_str());
				continue;
			}

			std::string fileExtension = fullPath.extension().string();

			auto loader = FindResourceLoaderForExtension(fileExtension);

			if (!loader)
			{
				LOG_CRIT("No IResourceLoader is associated with the file extension '%s'!", fileExtension.c_str());
				return nullptr;
			}			



			if (fs->IsAsset())
			{
				std::vector<uint8_t> fileData;
				fs->GetFileData(fullPath, fileData);

				resource = loader->LoadResourceFromMemory(fileData, fullPath, fs, options);
			}
			else
				resource = loader->LoadResourceFromFile(fullPath, fs, options);
			
			if (!resource)
			{
				//if (options && !options->silenceErrors)
				{
					LOG_CRIT("Failed to load resource '%S'", trueLocalPath.c_str());
					CON_ECHO("^rFailed to load resource '%s'", trueLocalPath.string().c_str());
				}
				return nullptr;
			}

			resource->_loader = loader;
			resource->_fs = fs;

			// set up the paths
			resource->_fsRelativePath = fs->GetRelativeResourcePath(trueLocalPath.wstring());
			resource->_absolutePath = fullPath;
			resource->_relativePath = trueLocalPath;		
			resource->_id = _currentResourceId++;

			_loadedResources[resource->GetFileSystemPath()] = resource;
			_loadedResourcesByAbsolute[NormalizeAbsoluteResourcePath(resource->_absolutePath)] = resource;
			_idToResourceMap[resource->_id] = resource;

			return resource;
		}

		// An absolute path that no mounted file system claims - a file on
		// another drive, or outside every data directory (e.g. a project's
		// .hexengine/thumbnail.png in the project browser, before any project
		// is mounted). Load it straight from disk. It gets a private disk-backed
		// FileSystem (the base class is plain fs::exists / DiskFile reads), not
		// the engine's default one: that may be EngineAssets.pkg, whose
		// existence check only consults the package's table of contents.
		if (localPath.is_absolute())
		{
			std::error_code ec;
			if (fs::is_regular_file(localPath, ec))
			{
				static FileSystem s_looseFiles(L"Loose");

				const fs::path absoluteKey = NormalizeAbsoluteResourcePath(localPath);
				const std::string fileExtension = localPath.extension().string();

				auto loader = FindResourceLoaderForExtension(fileExtension);
				if (!loader)
				{
					LOG_CRIT("No IResourceLoader is associated with the file extension '%s'!", fileExtension.c_str());
					return nullptr;
				}

				LOG_INFO("Loading resource '%S' from outside every mounted file system", localPath.c_str());

				resource = loader->LoadResourceFromFile(localPath, &s_looseFiles, options);
				if (!resource)
				{
					LOG_CRIT("Failed to load resource '%S'", localPath.c_str());
					CON_ECHO("^rFailed to load resource '%s'", localPath.string().c_str());
					return nullptr;
				}

				resource->_loader = loader;
				resource->_fs = &s_looseFiles;
				// The absolute path doubles as the key: there is no file-system
				// prefix that would make a shorter one unique.
				resource->_fsRelativePath = absoluteKey;
				resource->_absolutePath = localPath;
				resource->_relativePath = localPath;
				resource->_id = _currentResourceId++;

				_loadedResources[resource->GetFileSystemPath()] = resource;
				_loadedResourcesByAbsolute[absoluteKey] = resource;
				_idToResourceMap[resource->_id] = resource;

				return resource;
			}
		}

		return nullptr;
	}

	std::shared_ptr<IResource> ResourceSystem::LoadResourceAsync(const fs::path& path, ResourceLoadedFn callback)
	{
		// The job queue has its own lock + condition_variable; pushing wakes a
		// waiting worker immediately (no need to touch the resource-map _lock).
		_jobQueue.Push({ path, std::move(callback) });

		return nullptr;
	}

	void ResourceSystem::UnloadResource(IResource* resource)
	{
		std::unique_lock lock(_lock);

		_loadedResources.erase(resource->GetFileSystemPath());
		_loadedResourcesByAbsolute.erase(NormalizeAbsoluteResourcePath(resource->GetAbsolutePath()));
		_idToResourceMap.erase(resource->GetId());

		LOG_INFO("Unloading resource '%S'", resource->GetFileSystemPath().wstring().c_str());

		if (resource->_loader)
			resource->_loader->UnloadResource(resource);
		else
		{
			LOG_WARN("Trying to unload resource '%s' but it has no associated resource loader. This will cause a memory leak.", resource->GetFileSystemPath().filename().string().c_str());
		}
	}

	std::vector<std::string> ResourceSystem::GetSupportedFileExtensions() const
	{
		std::unique_lock lock(_lock);

		std::vector<std::string> res;

		for (auto&& loader : _resourceLoaders)
		{
			auto supportedResources = loader->GetSupportedResourceExtensions();

			res.insert(res.end(), supportedResources.begin(), supportedResources.end());
		}

		return res;
	}

	std::shared_ptr<IResource> ResourceSystem::FindResourceById(ResourceId id) const
	{
		std::unique_lock lock(_lock);

		auto it = _idToResourceMap.find(id);

		if (it == _idToResourceMap.end())
			return nullptr;

		return it->second.lock();
	}

	std::shared_ptr<IResource> ResourceSystem::FindResourceByFileName(const fs::path& fileName, bool matchFileNameOnly) const
	{
		std::unique_lock lock(_lock);

		if (matchFileNameOnly)
		{
			for (auto& it : _loadedResources)
			{
				if (it.first.filename() == fileName)
				{
					return it.second.lock();
				}
			}
		}
		else
		{
			auto it = _loadedResources.find(fileName);

			if (it != _loadedResources.end())
				return it->second.lock();
		}

		return nullptr;
	}

	std::vector<ResourceSystem::LoadedResourceInfo> ResourceSystem::EnumerateLoadedResources(size_t max) const
	{
		std::unique_lock lock(_lock);

		std::vector<LoadedResourceInfo> out;
		out.reserve((std::min<size_t>)(max, _idToResourceMap.size()));
		for (const auto& [id, weak] : _idToResourceMap)
		{
			if (out.size() >= max)
				break;
			auto res = weak.lock();
			if (!res)
				continue; // dead weak ref; skip (map is pruned lazily elsewhere)

			LoadedResourceInfo info;
			info.id       = id;
			info.fsPath   = res->GetFileSystemPath().wstring();
			info.absPath  = res->GetAbsolutePath().string();
			info.useCount = res.use_count() - 1; // discount our temporary lock
			out.push_back(std::move(info));
		}
		return out;
	}
}

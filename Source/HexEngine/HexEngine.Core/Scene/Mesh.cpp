
#include "Mesh.hpp"
#include "../HexEngine.hpp"
#include "MeshInstanceManager.hpp"
#include "../Math/FloatMath.hpp"
#include "../Graphics/MaterialLoader.hpp"
#include "../Entity/Component/RigidBody.hpp"
#include "../Physics/IRigidBody.hpp"
#include "../Environment/ClassRegistry.hpp"
#include <mutex>

//#include <noise.h>
#include <fastnoiselite/Cpp/FastNoiseLite.h>
#include <GeometricPrimitive.h>

namespace HexEngine
{
	Mesh::Mesh()
	{
		_objectBuffer = new PerObjectBuffer{};
	}
	Mesh::Mesh(const std::shared_ptr<Model>& model, const std::string& name)
	{
		_name = name;
		_model = model;

		if (auto lodStr = name.find("LOD"); lodStr != name.npos)
		{
			if (lodStr + 4 >= name.length())
			{
				auto lodString = name.substr(lodStr + 3, 1);

				_lodLevel = std::stoi(lodString);

				if (_model && _lodLevel > _model->GetMaxLOD())
				{
					_model->SetMaxLOD(_lodLevel);
				}
			}
			else if (auto lodEndStr = name.find_first_not_of("0123456789", lodStr+3); lodEndStr != name.npos)
			{
				if (lodEndStr > lodStr + 3)
				{
					auto lodString = name.substr(lodStr + 3, lodEndStr - (lodStr + 3));

					_lodLevel = std::stoi(lodString);

					if (_model && _lodLevel > _model->GetMaxLOD())
					{
						_model->SetMaxLOD(_lodLevel);
					}
				}
			}
		}

		_objectBuffer = new PerObjectBuffer{};
	}

	Mesh::Mesh(Mesh* other)
	{
		_name = other->_name;
		_model = other->_model;
		//_fileName = other->_fileName;

		_vertices = other->_vertices;
		_simpleVertices = other->_simpleVertices;
		_indices = other->_indices;

		_aabb = other->_aabb;
		_obb = other->_obb;

		_instance = CreateInstance();

		//CreateBuffers(other->_isDynamicMesh);

		_objectBuffer = new PerObjectBuffer{};

		_lodLevel = other->_lodLevel;

		_faceCount = other->_faceCount;

		_modelTransform = other->_modelTransform;

		/*_boneInfo = other->_boneInfo;
		_boneMap = other->_boneMap;
		_bones = other->_bones;
		_rootTransformation = other->_rootTransformation;

		_terrainParams = other->_terrainParams;

		if(other->_animData)
			_animData = other->_animData;*/
	}

	Mesh::~Mesh()
	{
		Destroy();

		SAFE_DELETE(_objectBuffer);

		// Unload the resources safely
		//
		/*for (int i = 0; i < MeshMaxMaterials; ++i)
		{
			SAFE_UNLOAD(_materials[i]);
		}*/
	}

	std::shared_ptr<Mesh> Mesh::Create(const fs::path& path)
	{
		return dynamic_pointer_cast<Mesh>(g_pEnv->GetResourceSystem().LoadResource(path));
	}

	std::shared_ptr<Mesh> Mesh::Create(const fs::path& path, MeshLoadOptions* options)
	{
		return dynamic_pointer_cast<Mesh>(g_pEnv->GetResourceSystem().LoadResource(path, options));
	}

	std::shared_ptr<Mesh> Mesh::CreateAsync(const fs::path& path, ResourceLoadedFn fn)
	{
		return dynamic_pointer_cast<Mesh>(g_pEnv->GetResourceSystem().LoadResourceAsync(path, fn));
	}

	const std::string& Mesh::GetName()
	{
		if (_cachedName.length() == 0)
		{
			std::string name;

			/*if (_relativePath.empty() == false)
			{
				fs::path modelPath = _relativePath;
				modelPath += fs::path::preferred_separator;

				name = modelPath.string();
			}*/

			name.append(_name);

			_cachedName = name;
		}

		return _cachedName;
	}

	const std::string& Mesh::GetFullName()
	{
		// Lazily cached, and meshes are shared between the scene-loading thread
		// and the main thread: two first callers assigning _cachedFullName at once
		// corrupted the string (crash in Mesh::CreateInstance during an editor
		// project load, 2026-11-27). Build it under a lock; once set it never changes.
		// The check itself is under the lock too: an unlocked length() check let a
		// second thread see the new size while the first was still inside the
		// string's reallocating assign, and copy from a null buffer (same crash,
		// 2026-12-03). Uncontended, the lock costs nanoseconds.
		static std::mutex s_fullNameMutex;
		std::lock_guard<std::mutex> lock(s_fullNameMutex);
		if (_cachedFullName.length() == 0)
		{
			std::string name;

			if (_relativePath.empty() == false)
			{
				fs::path modelPath = _relativePath;
				modelPath += fs::path::preferred_separator;

				name = modelPath.string();
			}

			/*if (_fileName.empty() == false)
			{
				fs::path modelPath = _fileName;
				modelPath += fs::path::preferred_separator;

				name.append(modelPath.string());
			}*/

			if (_materialName.empty() == false)
			{
				name.append(_materialName);
			}
			//else
				name.append(_name);

			if (_lodLevel != -1)
				name.append("LOD" + std::to_string(_lodLevel));

			_cachedFullName = name;
		}

		return _cachedFullName;
	}

	void Mesh::Destroy()
	{
		// Delete the buffers
		//
		SAFE_DELETE(_vertexBuffer);
		SAFE_DELETE(_indexBuffer);
		SAFE_DELETE(_simpleVertexBuffer);
		_vertexBufferCapacity = 0;
		_simpleVertexBufferCapacity = 0;
		_indexBufferCapacity = 0;
		_isDynamicMesh = false;

		// And finally delete the mesh instance
		//
		/*if (_instance)
		{
			if (gMeshInstanceManager.DestroyInstance(_instance, this))
			{
				_model.reset();
			}
		}*/
		SAFE_DELETE(_instance);
	}

	void Mesh::Clear()
	{
		++_geometryRevision;
		_vertices.clear();
		_indices.clear();
		_simpleVertices.clear();
	}

	Mesh* Mesh::Clone()
	{
		return new Mesh(this);
	}

	MeshInstance* Mesh::CreateInstance()
	{
		if (_instance)
		{
			_instance->AddRef();
			return _instance;
		}

		//_instance = gMeshInstanceManager.CreateInstance(this);

		MeshInstance* meshInstance = new MeshInstance;

		static int32_t _idBase = 0;

		meshInstance->_instanceBufferNumElements = 0;
		meshInstance->_mesh = this;
		meshInstance->_meshName = GetFullName();
		meshInstance->_refCount = 1;
		meshInstance->_id = _idBase++;

		meshInstance->_simpleInstance->_instanceBufferNumElements = 0;
		meshInstance->_simpleInstance->_mesh = this;
		meshInstance->_simpleInstance->_meshName = GetFullName();
		meshInstance->_simpleInstance->_refCount = 1;
		meshInstance->_simpleInstance->_id = meshInstance->_id;

		_instance = meshInstance;

		return _instance;
	}

	const std::vector<MeshIndexFormat>& Mesh::GetIndices() const
	{
		return _indices;
	}

	const std::vector<MeshVertex>& Mesh::GetVertices() const
	{
		return _vertices;
	}

	uint32_t Mesh::GetNumFaces() const
	{
		return _faceCount;
	}

	//void Mesh::SetPaths(const fs::path& path, FileSystem* fileSystem)
	//{
	//	_relativePath = fs::relative(path, fileSystem->GetDataDirectory());
	//	//_fileName = path.stem().string();
	//	_fsRelativePath = fileSystem->GetRelativeResourcePath(_relativePath);
	//	_absolutePath = path;
	//}

	bool Mesh::CreateBuffers()
	{
		_isDynamicMesh = false;
		if (_vertexBuffer != nullptr || _indexBuffer != nullptr)
		{
			LOG_WARN("Trying to create vertex or index buffers for a Mesh when it already has a buffer is ok, but might indicate resources are being wasted");
			return false;
		}

		if (_vertexBuffer == nullptr)
		{
			_vertexBuffer = g_pEnv->_graphicsDevice->CreateVertexBuffer(
				(int32_t)_vertices.size() * sizeof(MeshVertex),
				sizeof(MeshVertex),
				D3D11_USAGE_DEFAULT,
				0,
				_vertices.data());

			if (!_vertexBuffer)
			{
				return false;
			}

			_vertexBufferCapacity = static_cast<uint32_t>(_vertices.size());
		}

		if (_simpleVertexBuffer == nullptr)
		{
			_simpleVertexBuffer = g_pEnv->_graphicsDevice->CreateVertexBuffer(
				(int32_t)_simpleVertices.size() * sizeof(SimpleMeshVertex),
				sizeof(SimpleMeshVertex),
				D3D11_USAGE_DEFAULT,
				0,
				_simpleVertices.data());

			if (!_simpleVertexBuffer)
			{
				return false;
			}

			_simpleVertexBufferCapacity = static_cast<uint32_t>(_simpleVertices.size());
		}

		if (_indexBuffer == nullptr)
		{
			_indexBuffer = g_pEnv->_graphicsDevice->CreateIndexBuffer(
				(int32_t)_indices.size() * sizeof(MeshIndexFormat),
				sizeof(MeshIndexFormat),
				D3D11_USAGE_DEFAULT,
				0,
				_indices.data());

			if (!_indexBuffer)
			{
				return false;
			}

			_indexBufferCapacity = static_cast<uint32_t>(_indices.size());
		}

		return true;
	}

	bool Mesh::CreateDynamicBuffers(uint32_t vertexCapacity, uint32_t indexCapacity)
	{
		const uint32_t safeVertexCapacity = std::max(1u, vertexCapacity);
		const uint32_t safeIndexCapacity = std::max(1u, indexCapacity);

		SAFE_DELETE(_vertexBuffer);
		SAFE_DELETE(_simpleVertexBuffer);
		SAFE_DELETE(_indexBuffer);

		_vertexBuffer = g_pEnv->_graphicsDevice->CreateVertexBuffer(
			static_cast<int32_t>(safeVertexCapacity * sizeof(MeshVertex)),
			sizeof(MeshVertex),
			D3D11_USAGE_DYNAMIC,
			D3D11_CPU_ACCESS_WRITE);
		if (_vertexBuffer == nullptr)
		{
			return false;
		}

		_simpleVertexBuffer = g_pEnv->_graphicsDevice->CreateVertexBuffer(
			static_cast<int32_t>(safeVertexCapacity * sizeof(SimpleMeshVertex)),
			sizeof(SimpleMeshVertex),
			D3D11_USAGE_DYNAMIC,
			D3D11_CPU_ACCESS_WRITE);
		if (_simpleVertexBuffer == nullptr)
		{
			SAFE_DELETE(_vertexBuffer);
			return false;
		}

		_indexBuffer = g_pEnv->_graphicsDevice->CreateIndexBuffer(
			static_cast<int32_t>(safeIndexCapacity * sizeof(MeshIndexFormat)),
			sizeof(MeshIndexFormat),
			D3D11_USAGE_DYNAMIC,
			D3D11_CPU_ACCESS_WRITE);
		if (_indexBuffer == nullptr)
		{
			SAFE_DELETE(_vertexBuffer);
			SAFE_DELETE(_simpleVertexBuffer);
			return false;
		}

		_vertexBufferCapacity = safeVertexCapacity;
		_simpleVertexBufferCapacity = safeVertexCapacity;
		_indexBufferCapacity = safeIndexCapacity;
		_isDynamicMesh = true;
		return true;
	}

	bool Mesh::UpdateDynamicGeometry(const std::vector<MeshVertex>& vertices, const std::vector<MeshIndexFormat>& indices)
	{
		if (!_isDynamicMesh)
		{
			return false;
		}

		if (vertices.empty() || indices.empty())
		{
			Clear();
			_faceCount = 0;
			return true;
		}

		if (_vertexBuffer == nullptr || _simpleVertexBuffer == nullptr || _indexBuffer == nullptr ||
			static_cast<uint32_t>(vertices.size()) > _vertexBufferCapacity ||
			static_cast<uint32_t>(indices.size()) > _indexBufferCapacity)
		{
			const uint32_t growVertexCapacity = std::max(static_cast<uint32_t>(vertices.size()), std::max(1u, _vertexBufferCapacity * 2u));
			const uint32_t growIndexCapacity = std::max(static_cast<uint32_t>(indices.size()), std::max(1u, _indexBufferCapacity * 2u));
			if (!CreateDynamicBuffers(growVertexCapacity, growIndexCapacity))
			{
				return false;
			}
		}

		++_geometryRevision;
		_vertices = vertices;
		_indices = indices;
		_simpleVertices.clear();
		_simpleVertices.reserve(vertices.size());
		for (const auto& vertex : vertices)
		{
			SimpleMeshVertex smv;
			smv._position = vertex._position;
			smv._texcoord = vertex._texcoord;
			_simpleVertices.push_back(smv);
		}

		_vertexBuffer->SetVertexData(reinterpret_cast<uint8_t*>(_vertices.data()), static_cast<uint32_t>(_vertices.size() * sizeof(MeshVertex)));
		_simpleVertexBuffer->SetVertexData(reinterpret_cast<uint8_t*>(_simpleVertices.data()), static_cast<uint32_t>(_simpleVertices.size() * sizeof(SimpleMeshVertex)));
		_indexBuffer->SetIndexData(reinterpret_cast<uint8_t*>(_indices.data()), static_cast<uint32_t>(_indices.size() * sizeof(MeshIndexFormat)));
		_faceCount = static_cast<uint32_t>(_indices.size() / 3);
		return true;
	}

	void Mesh::SetBuffers(bool isShadowMap)
	{
		auto graphicsDevice = g_pEnv->_graphicsDevice;

		// Set the vertex and index buffers
		graphicsDevice->SetIndexBuffer(_indexBuffer);
		graphicsDevice->SetVertexBuffer(0, isShadowMap ? _simpleVertexBuffer : _vertexBuffer);
		graphicsDevice->SetTopology(HexEngine::PrimitiveTopology::TriangleList);
	}	

	void Mesh::AddVertex(const MeshVertex& vertex)
	{
		MeshVertex vertexFixed;
		vertexFixed = vertex;
		vertexFixed._position.w = 1.0f;

		++_geometryRevision;
		_vertices.push_back(vertexFixed);

		SimpleMeshVertex smv;
		smv._position = vertexFixed._position;
		smv._texcoord = vertexFixed._texcoord;

		_simpleVertices.push_back(smv);
	}

	void Mesh::AddIndex(const MeshIndexFormat index)
	{
		++_geometryRevision;
		_indices.push_back(index);
	}

	void Mesh::AddVertices(const std::vector<MeshVertex>& vertices)
	{
		for (auto& vertex : vertices)
		{
			AddVertex(vertex);
		}
	}

	void Mesh::AddIndices(const std::vector<MeshIndexFormat>& indices)
	{
		++_geometryRevision;
		_indices.insert(_indices.end(), indices.begin(), indices.end());
	}

	namespace
	{
		// A moving object: a vehicle (traffic, transit, ridden) or anything with a
		// non-static rigid body, on the entity or up its parent chain. Its snow /
		// dust pattern is keyed on object space (OBJECT_FLAGS_DYNAMIC) so it rides
		// with it instead of sliding across the body as it drives.
		bool IsMoverEntity(Entity* entity)
		{
			static ComponentId s_ids[4] = {};
			static bool s_valid[4] = {};
			static bool s_resolved = false;
			if (!s_resolved && g_pEnv != nullptr && g_pEnv->_classRegistry != nullptr)
			{
				static const char* kNames[4] = { "VehicleComponent", "DrivableComponent", "TransitVehicleComponent", "PathMoverComponent" };
				int32_t found = 0;
				for (int32_t i = 0; i < 4; ++i)
					if (auto* c = g_pEnv->_classRegistry->Find(std::string(kNames[i])); c != nullptr)
					{
						s_ids[i] = c->compId;
						s_valid[i] = true;
						++found;
					}
				// Plugins load before anything renders; resolve once Core's own
				// DrivableComponent is registered (a project without the CitySim
				// plugin simply has no VehicleComponent id).
				s_resolved = s_valid[1];
			}
			// Runs per draw call: signature bit tests only, the component list is
			// scanned just for entities that really have a RigidBody.
			const ComponentId rbId = RigidBody::_GetComponentId();
			int32_t depth = 0;
			for (Entity* e = entity; e != nullptr && depth < 8; e = e->GetParent(), ++depth)
			{
				const ComponentSignature& sig = e->GetComponentSignature();
				for (int32_t i = 0; i < 4; ++i)
					if (s_valid[i] && sig.Has(s_ids[i]))
						return true;
				if (!sig.Has(rbId))
					continue;
				if (auto* rb = e->GetComponent<RigidBody>(); rb != nullptr)
					if (auto* irb = rb->GetIRigidBody(); irb != nullptr && irb->GetBodyType() != IRigidBody::BodyType::Static)
						return true;
			}
			return false;
		}
	}

	void Mesh::UpdateConstantBuffer(Entity* entity, const math::Matrix& localTM, Material* material, int32_t instanceId, bool isTransparencyPhase)
	{
		// Write the per-object constant buffer
		auto perObjectBuffer = g_pEnv->_graphicsDevice->GetEngineConstantBuffer(EngineConstantBuffer::PerObjectBuffer);


		if (!perObjectBuffer)
		{
			LOG_WARN("Invalid per-object constant buffer");
			return;
		}

		_objectBuffer->_worldMatrix = localTM.Transpose();
		_objectBuffer->_flags = material->GetObjectFlags();
		_objectBuffer->entityId = instanceId;
		_objectBuffer->cullDistance = material->GetCullDistance();
		_objectBuffer->pad = 0;

		_objectBuffer->_flags |= GetAnimationObjectFlags();
		if (entity != nullptr && IsMoverEntity(entity))
			_objectBuffer->_flags |= OBJECT_FLAGS_DYNAMIC;

		_objectBuffer->_material = material->_properties;
		_objectBuffer->_material.isInTransparencyPhase = isTransparencyPhase ? 1 : 0;

		perObjectBuffer->Write(_objectBuffer, sizeof(PerObjectBuffer));

	}

	void Mesh::SetNumFaces(uint32_t numFaces)
	{
		++_geometryRevision;
		_faceCount = numFaces;
	}

	const dx::BoundingBox& Mesh::GetAABB() const
	{
		return _aabb;
	}

	const dx::BoundingOrientedBox& Mesh::GetOBB() const
	{
		return _obb;
	}

	void Mesh::SetAABB(const dx::BoundingBox& aabb)
	{
		_aabb = aabb;
	}

	void Mesh::SetOBB(const dx::BoundingOrientedBox& obb)
	{
		_obb = obb;
	}

	bool Mesh::TranslateGeometry(const math::Vector3& offset)
	{
		if (HasAnimations() || _isDynamicMesh || _vertices.empty())
			return false;

		for (auto& v : _vertices)
		{
			v._position.x += offset.x;
			v._position.y += offset.y;
			v._position.z += offset.z;
		}
		for (auto& v : _simpleVertices)
		{
			v._position.x += offset.x;
			v._position.y += offset.y;
			v._position.z += offset.z;
		}
		++_geometryRevision;

		_aabb.Center.x += offset.x;
		_aabb.Center.y += offset.y;
		_aabb.Center.z += offset.z;
		_obb.Center.x += offset.x;
		_obb.Center.y += offset.y;
		_obb.Center.z += offset.z;

		// A live mesh already has immutable (USAGE_DEFAULT) buffers: drop and
		// recreate them from the moved CPU data. CreateBuffers refuses to run
		// while any buffer still exists.
		if (_vertexBuffer != nullptr || _indexBuffer != nullptr || _simpleVertexBuffer != nullptr)
		{
			SAFE_DELETE(_vertexBuffer);
			SAFE_DELETE(_indexBuffer);
			SAFE_DELETE(_simpleVertexBuffer);
			_vertexBufferCapacity = 0;
			_simpleVertexBufferCapacity = 0;
			_indexBufferCapacity = 0;
			if (!CreateBuffers())
			{
				LOG_WARN("Mesh '%s': failed to recreate GPU buffers after TranslateGeometry", GetName().c_str());
				return false;
			}
		}
		return true;
	}

	uint32_t Mesh::GetNumIndices() const
	{
		return (uint32_t)_indices.size();
	}

	uint32_t Mesh::GetNumVertices() const
	{
		return (uint32_t)_vertices.size();
	}

	MeshInstance* Mesh::GetInstance()
	{
		return _instance;
	}

	/*MeshRenderer* Mesh::GetMeshRenderer()
	{
		return _meshRenderer;
	}*/

#if 0
	Mesh* Mesh::CreatePlane(uint32_t resolution, float uvScale)
	{
		resolution += 1;

		Mesh* mesh = new Mesh(nullptr, "Plane");

		std::vector<MeshVertex> vertices;
		std::vector<uint32_t> indices;

		uint32_t vertexCount = resolution * resolution;
		uint32_t faceCount = (resolution - 1) * (resolution - 1) * 2;

		vertices.resize(vertexCount);

		const float width = 1.0f;
		const float halfWidth = width * 0.5f;

		float dx = width / ((float)resolution - 1);
		float dz = width / ((float)resolution - 1);

		float du = uvScale / ((float)resolution - 1);
		float dv = uvScale / ((float)resolution - 1);

		for (uint32_t i = 0; i < resolution; ++i)
		{
			float z = halfWidth - i * dz;

			for (uint32_t j = 0; j < resolution; ++j)
			{
				float x = -halfWidth + j * dx;

				//height = GetHeight(x, z);

				vertices[i * resolution + j]._position = DirectX::XMFLOAT4(x, 0.0f, z, 1.0f);
				vertices[i * resolution + j]._texcoord = DirectX::XMFLOAT2((float)i * du, (float)j * dv);
				vertices[i * resolution + j]._normal = math::Vector3(0, 1, 0);
			}
		}

		indices.resize(faceCount * 3);

		uint32_t k = 0;

		for (uint32_t i = 0; i < resolution - 1; ++i)
		{
			for (uint32_t j = 0; j < resolution - 1; ++j)
			{
				indices[k + 0] = i * resolution + j;
				indices[k + 1] = i * resolution + j + 1;
				indices[k + 2] = (i + 1) * resolution + j;
				indices[k + 3] = (i + 1) * resolution + j;
				indices[k + 4] = i * resolution + j + 1;
				indices[k + 5] = (i + 1) * resolution + j + 1;

				k += 6;
			}
		}

		mesh->AddVertices(vertices);
		mesh->AddIndices(indices);
		mesh->CreateBuffers(false);

		dx::BoundingBox::CreateFromPoints(mesh->GetAABB(), vertices.size(), (const math::Vector3*)vertices.data(), sizeof(MeshVertex));
		dx::BoundingOrientedBox::CreateFromBoundingBox(mesh->GetOBB(), mesh->GetAABB());

		return mesh;
	}
#endif

	int32_t Mesh::GetLodLevel() const
	{
		return _lodLevel;
	}

	void Mesh::SetLodLevel(int32_t level)
	{
		_lodLevel = level;
	}

	int32_t Mesh::GetMaxLodLevel() const
	{
		return _maxLodLevel;
	}

	void Mesh::SetMaxLodLevel(int32_t level)
	{
		_maxLodLevel = level;
	}

	std::shared_ptr<Material> Mesh::GetMaterial() const
	{
		return _material;
	}

	void Mesh::SetMaterial(std::shared_ptr<Material> material)
	{
		if (material)
		{
			_material = material;
		}
		else
		{
			_material.reset();
		}
	}

	void Mesh::SetMaterialName(const std::string& matName)
	{
		_materialName = matName;
	}

	const std::string& Mesh::GetMaterialName() const
	{
		return _materialName;
	}
}

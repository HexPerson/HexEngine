#include "MaterialGraph.hpp"
#include "Material.hpp"
#include <algorithm>
#include <format>

namespace HexEngine
{
	namespace
	{
		constexpr const char* kTypeScalar = "Scalar";
		constexpr const char* kTypeVec2 = "Vector2";
		constexpr const char* kTypeVec3 = "Vector3";
		constexpr const char* kTypeVec4 = "Vector4";
		constexpr const char* kTypeTex2D = "Texture2D";
		constexpr const char* kTypeUv = "UV";
	}

	MaterialGraphNode* MaterialGraph::FindNode(const std::string& id)
	{
		for (auto& node : nodes)
		{
			if (node.id == id)
				return &node;
		}

		return nullptr;
	}

	const MaterialGraphNode* MaterialGraph::FindNode(const std::string& id) const
	{
		for (const auto& node : nodes)
		{
			if (node.id == id)
				return &node;
		}

		return nullptr;
	}

	MaterialGraphNode* MaterialGraph::FindPbrOutputNode()
	{
		for (auto& node : nodes)
		{
			if (node.nodeType == MaterialGraphNodeType::PbrOutput)
				return &node;
		}
		return nullptr;
	}

	const MaterialGraphNode* MaterialGraph::FindPbrOutputNode() const
	{
		for (const auto& node : nodes)
		{
			if (node.nodeType == MaterialGraphNodeType::PbrOutput)
				return &node;
		}
		return nullptr;
	}

	MaterialGraphNode MaterialGraph::CreatePbrOutputNode(const std::string& id, const math::Vector2& position)
	{
		// Pin ids match the seven MaterialGraphOutputSemantic names so the
		// compiler can map pin -> semantic by string. Display labels match
		// the seven original Output nodes so artists migrating from the old
		// layout see familiar labels.
		MaterialGraphNode node;
		node.id = id;
		node.nodeType = MaterialGraphNodeType::PbrOutput;
		node.displayName = "PBR Output";
		node.position = position;
		node.inputPins.push_back({ "BaseColor",  "BaseColor",  MaterialGraphValueType::Vector4, MaterialGraphPinDirection::Input });
		node.inputPins.push_back({ "Normal",     "Normal",     MaterialGraphValueType::Vector4, MaterialGraphPinDirection::Input });
		node.inputPins.push_back({ "Roughness",  "Roughness",  MaterialGraphValueType::Scalar,  MaterialGraphPinDirection::Input });
		node.inputPins.push_back({ "Metallic",   "Metallic",   MaterialGraphValueType::Scalar,  MaterialGraphPinDirection::Input });
		node.inputPins.push_back({ "Emissive",   "Emissive",   MaterialGraphValueType::Vector4, MaterialGraphPinDirection::Input });
		node.inputPins.push_back({ "Opacity",    "Opacity",    MaterialGraphValueType::Scalar,  MaterialGraphPinDirection::Input });
		node.inputPins.push_back({ "Smoothness", "Smoothness", MaterialGraphValueType::Scalar,  MaterialGraphPinDirection::Input });
		return node;
	}

	namespace
	{
		math::Vector4 FoldNodeOutput(const MaterialGraph& graph, const std::string& nodeId, int32_t depth);

		math::Vector4 FoldInputPin(
			const MaterialGraph& graph,
			const MaterialGraphNode& node,
			const char* pinId,
			const math::Vector4& unconnected,
			int32_t depth)
		{
			for (const auto& connection : graph.connections)
			{
				if (connection.toNodeId == node.id && connection.toPinId == pinId)
					return FoldNodeOutput(graph, connection.fromNodeId, depth);
			}
			return unconnected;
		}

		math::Vector4 FoldNodeOutput(const MaterialGraph& graph, const std::string& nodeId, int32_t depth)
		{
			const math::Vector4 identity(1.0f, 1.0f, 1.0f, 1.0f);
			if (depth <= 0)
				return identity;
			const auto* node = graph.FindNode(nodeId);
			if (node == nullptr)
				return identity;

			switch (node->nodeType)
			{
			case MaterialGraphNodeType::ScalarConstant:
			case MaterialGraphNodeType::ScalarParameter:
			case MaterialGraphNodeType::WeatherScalar:
				return math::Vector4(node->scalarValue, node->scalarValue, node->scalarValue, node->scalarValue);
			case MaterialGraphNodeType::VectorConstant:
			case MaterialGraphNodeType::VectorParameter:
			case MaterialGraphNodeType::WeatherVector:
				return node->vectorValue;
			case MaterialGraphNodeType::Add:
				return FoldInputPin(graph, *node, "A", math::Vector4::Zero, depth - 1)
					+ FoldInputPin(graph, *node, "B", math::Vector4::Zero, depth - 1);
			case MaterialGraphNodeType::Multiply:
				return FoldInputPin(graph, *node, "A", identity, depth - 1)
					* FoldInputPin(graph, *node, "B", identity, depth - 1);
			case MaterialGraphNodeType::Lerp:
			{
				const math::Vector4 a = FoldInputPin(graph, *node, "A", math::Vector4::Zero, depth - 1);
				const math::Vector4 b = FoldInputPin(graph, *node, "B", identity, depth - 1);
				const math::Vector4 alpha = FoldInputPin(graph, *node, "Alpha", math::Vector4(0.5f, 0.5f, 0.5f, 0.5f), depth - 1);
				return math::Vector4::Lerp(a, b, alpha.x);
			}
			case MaterialGraphNodeType::OneMinus:
				return identity - FoldInputPin(graph, *node, "In", math::Vector4::Zero, depth - 1);
			// Texture/geometry-dependent nodes have no flat CPU value. Identity
			// keeps the surrounding constant chain intact; the sampled texture
			// itself reaches CPU consumers through the material's texture
			// bindings, so folding it to 1 avoids counting it twice.
			case MaterialGraphNodeType::TextureSample:
			case MaterialGraphNodeType::TextureParameter:
			case MaterialGraphNodeType::TexCoord:
			case MaterialGraphNodeType::NormalMap:
			default:
				return identity;
			}
		}
	}

	math::Vector4 MaterialGraph::EvaluateConstantColor(MaterialGraphOutputSemantic semantic, const math::Vector4& fallback) const
	{
		for (const auto& output : outputs)
		{
			if (output.semantic != semantic)
				continue;
			if (output.nodeId.empty() || output.pinId.empty())
				break;
			return FoldNodeOutput(*this, output.nodeId, 32);
		}

		// Graphs that only wire the unified PbrOutput node (no outputs table
		// entry for this semantic): follow the matching input pin instead.
		if (const auto* pbrOut = FindPbrOutputNode(); pbrOut != nullptr)
		{
			const char* pinName = OutputSemanticToString(semantic);
			for (const auto& connection : connections)
			{
				if (connection.toNodeId == pbrOut->id && connection.toPinId == pinName)
					return FoldNodeOutput(*this, connection.fromNodeId, 32);
			}
		}

		return fallback;
	}

	namespace
	{
		// value = a + b * night
		struct NightLin
		{
			math::Vector4 a = math::Vector4::Zero;
			math::Vector4 b = math::Vector4::Zero;
		};

		NightLin LinAdd(const NightLin& x, const NightLin& y) { return { x.a + y.a, x.b + y.b }; }
		NightLin LinSub(const NightLin& x, const NightLin& y) { return { x.a - y.a, x.b - y.b }; }
		// (xa + xb n)(ya + yb n) with n^2 folded to n: exact at n = 0 and n = 1.
		NightLin LinMul(const NightLin& x, const NightLin& y) { return { x.a * y.a, x.a * y.b + x.b * y.a + x.b * y.b }; }

		// value = T * tex + con (T = the sampled emission texture)
		struct EmissionTerm
		{
			NightLin tex;
			NightLin con;
			fs::path texture;
		};

		struct EmissionFoldContext
		{
			const MaterialGraph& graph;
			const std::vector<MaterialGraphParameterOverride>* overrides;
			bool approximate = false;
		};

		EmissionTerm EmissionConstant(const math::Vector4& v)
		{
			EmissionTerm t;
			t.con.a = v;
			return t;
		}

		void MergeTexture(EmissionFoldContext& ctx, EmissionTerm& r, const EmissionTerm& x, const EmissionTerm& y)
		{
			r.texture = !x.texture.empty() ? x.texture : y.texture;
			if (!x.texture.empty() && !y.texture.empty() && x.texture != y.texture)
				ctx.approximate = true; // two different textures: the bake samples the first
		}

		EmissionTerm EmissionAdd(EmissionFoldContext& ctx, const EmissionTerm& x, const EmissionTerm& y)
		{
			EmissionTerm r;
			r.tex = LinAdd(x.tex, y.tex);
			r.con = LinAdd(x.con, y.con);
			MergeTexture(ctx, r, x, y);
			return r;
		}

		EmissionTerm EmissionMul(EmissionFoldContext& ctx, const EmissionTerm& x, const EmissionTerm& y)
		{
			// (T xt + xc)(T yt + yc) = T^2 xt yt + T (xt yc + xc yt) + xc yc,
			// with T^2 folded to T (one sample stands in for both factors).
			EmissionTerm r;
			r.tex = LinAdd(LinAdd(LinMul(x.tex, y.tex), LinMul(x.tex, y.con)), LinMul(x.con, y.tex));
			r.con = LinMul(x.con, y.con);
			MergeTexture(ctx, r, x, y);
			return r;
		}

		EmissionTerm EmissionSplatX(const EmissionTerm& x)
		{
			EmissionTerm r = x;
			r.tex.a = math::Vector4(x.tex.a.x, x.tex.a.x, x.tex.a.x, x.tex.a.x);
			r.tex.b = math::Vector4(x.tex.b.x, x.tex.b.x, x.tex.b.x, x.tex.b.x);
			r.con.a = math::Vector4(x.con.a.x, x.con.a.x, x.con.a.x, x.con.a.x);
			r.con.b = math::Vector4(x.con.b.x, x.con.b.x, x.con.b.x, x.con.b.x);
			return r;
		}

		EmissionTerm FoldEmissionNode(EmissionFoldContext& ctx, const std::string& nodeId, int32_t depth);

		bool FindEmissionInput(const EmissionFoldContext& ctx, const MaterialGraphNode& node, const char* pinId, std::string& fromNodeId)
		{
			for (const auto& connection : ctx.graph.connections)
			{
				if (connection.toNodeId == node.id && connection.toPinId == pinId)
				{
					fromNodeId = connection.fromNodeId;
					return true;
				}
			}
			return false;
		}

		EmissionTerm FoldEmissionInput(EmissionFoldContext& ctx, const MaterialGraphNode& node, const char* pinId, const math::Vector4& unconnected, int32_t depth)
		{
			std::string from;
			if (FindEmissionInput(ctx, node, pinId, from))
				return FoldEmissionNode(ctx, from, depth);
			return EmissionConstant(unconnected);
		}

		// Parameter value as the compiler resolves it: node value, then the
		// graph's parameter table, then the instance override.
		void ResolveEmissionParameter(const EmissionFoldContext& ctx, const MaterialGraphNode& node,
			MaterialGraphValueType& type, float& scalar, math::Vector4& vec, fs::path& texture)
		{
			type = node.nodeType == MaterialGraphNodeType::TextureParameter ? MaterialGraphValueType::Texture2D
				: (node.nodeType == MaterialGraphNodeType::ScalarParameter ? MaterialGraphValueType::Scalar : MaterialGraphValueType::Vector4);
			scalar = node.scalarValue;
			vec = node.vectorValue;
			texture = node.texturePath;
			if (node.parameterName.empty())
				return;
			for (const auto& p : ctx.graph.parameters)
			{
				if (p.name == node.parameterName)
				{
					type = p.valueType;
					scalar = p.scalarValue;
					vec = p.vectorValue;
					texture = p.texturePath;
					break;
				}
			}
			if (ctx.overrides != nullptr)
			{
				for (const auto& o : *ctx.overrides)
				{
					if (o.name == node.parameterName)
					{
						type = o.valueType;
						scalar = o.scalarValue;
						vec = o.vectorValue;
						texture = o.texturePath;
						break;
					}
				}
			}
		}

		EmissionTerm FoldEmissionNode(EmissionFoldContext& ctx, const std::string& nodeId, int32_t depth)
		{
			const math::Vector4 identity(1.0f, 1.0f, 1.0f, 1.0f);
			const auto* node = ctx.graph.FindNode(nodeId);
			if (depth <= 0 || node == nullptr)
			{
				ctx.approximate = true;
				return EmissionConstant(identity);
			}

			switch (node->nodeType)
			{
			case MaterialGraphNodeType::ScalarConstant:
				return EmissionConstant(math::Vector4(node->scalarValue, node->scalarValue, node->scalarValue, node->scalarValue));
			case MaterialGraphNodeType::VectorConstant:
				return EmissionConstant(node->vectorValue);
			case MaterialGraphNodeType::ScalarParameter:
			case MaterialGraphNodeType::VectorParameter:
			case MaterialGraphNodeType::TextureParameter:
			{
				MaterialGraphValueType type;
				float scalar;
				math::Vector4 vec;
				fs::path texture;
				ResolveEmissionParameter(ctx, *node, type, scalar, vec, texture);
				if (type == MaterialGraphValueType::Texture2D)
				{
					// A bare texture object: only meaningful through a
					// TextureSample, which reads the path itself.
					EmissionTerm t = EmissionConstant(identity);
					t.texture = texture;
					return t;
				}
				if (type == MaterialGraphValueType::Scalar)
					return EmissionConstant(math::Vector4(scalar, scalar, scalar, scalar));
				return EmissionConstant(vec);
			}
			case MaterialGraphNodeType::WeatherScalar:
			{
				if (node->parameterName == "night" || node->parameterName == "nightFactor")
				{
					EmissionTerm t;
					t.con.b = identity;
					return t;
				}
				ctx.approximate = true;
				return EmissionConstant(math::Vector4(node->scalarValue, node->scalarValue, node->scalarValue, node->scalarValue));
			}
			case MaterialGraphNodeType::WeatherVector:
				ctx.approximate = true;
				return EmissionConstant(node->vectorValue);
			case MaterialGraphNodeType::TextureSample:
			{
				fs::path texture = node->texturePath;
				std::string from;
				if (FindEmissionInput(ctx, *node, "Tex", from))
				{
					const EmissionTerm src = FoldEmissionNode(ctx, from, depth - 1);
					if (!src.texture.empty())
						texture = src.texture;
				}
				std::string uvFrom;
				if (FindEmissionInput(ctx, *node, "UV", uvFrom))
					ctx.approximate = true; // custom UVs: the bake samples the mesh UVs
				EmissionTerm t;
				if (texture.empty())
				{
					ctx.approximate = true;
					t.con.a = identity;
					return t;
				}
				t.tex.a = identity;
				t.texture = texture;
				return t;
			}
			case MaterialGraphNodeType::Add:
				return EmissionAdd(ctx,
					FoldEmissionInput(ctx, *node, "A", math::Vector4::Zero, depth - 1),
					FoldEmissionInput(ctx, *node, "B", math::Vector4::Zero, depth - 1));
			case MaterialGraphNodeType::Multiply:
				return EmissionMul(ctx,
					FoldEmissionInput(ctx, *node, "A", identity, depth - 1),
					FoldEmissionInput(ctx, *node, "B", identity, depth - 1));
			case MaterialGraphNodeType::Lerp:
			{
				// a + (b - a) * alpha.x
				const EmissionTerm a = FoldEmissionInput(ctx, *node, "A", math::Vector4::Zero, depth - 1);
				const EmissionTerm b = FoldEmissionInput(ctx, *node, "B", identity, depth - 1);
				const EmissionTerm alpha = EmissionSplatX(FoldEmissionInput(ctx, *node, "Alpha", math::Vector4(0.5f, 0.5f, 0.5f, 0.5f), depth - 1));
				EmissionTerm diff;
				diff.tex = LinSub(b.tex, a.tex);
				diff.con = LinSub(b.con, a.con);
				MergeTexture(ctx, diff, b, a);
				return EmissionAdd(ctx, a, EmissionMul(ctx, diff, alpha));
			}
			case MaterialGraphNodeType::OneMinus:
			{
				const EmissionTerm x = FoldEmissionInput(ctx, *node, "In", math::Vector4::Zero, depth - 1);
				EmissionTerm r;
				r.tex = LinSub(NightLin{}, x.tex);
				r.con = LinSub(NightLin{ identity, math::Vector4::Zero }, x.con);
				r.texture = x.texture;
				return r;
			}
			case MaterialGraphNodeType::TexCoord:
			case MaterialGraphNodeType::NormalMap:
			default:
				ctx.approximate = true;
				return EmissionConstant(identity);
			}
		}
	}

	MaterialGraphEmissionForm MaterialGraph::EvaluateEmissionForm(const std::vector<MaterialGraphParameterOverride>* overrides) const
	{
		MaterialGraphEmissionForm form;
		std::string sourceNodeId;
		for (const auto& output : outputs)
		{
			if (output.semantic != MaterialGraphOutputSemantic::Emissive)
				continue;
			if (!output.nodeId.empty() && !output.pinId.empty())
				sourceNodeId = output.nodeId;
			break;
		}
		if (sourceNodeId.empty())
		{
			if (const auto* pbrOut = FindPbrOutputNode(); pbrOut != nullptr)
			{
				const char* pinName = OutputSemanticToString(MaterialGraphOutputSemantic::Emissive);
				for (const auto& connection : connections)
				{
					if (connection.toNodeId == pbrOut->id && connection.toPinId == pinName)
					{
						sourceNodeId = connection.fromNodeId;
						break;
					}
				}
			}
		}
		if (sourceNodeId.empty())
			return form;

		EmissionFoldContext ctx{ *this, overrides };
		const EmissionTerm term = FoldEmissionNode(ctx, sourceNodeId, 32);
		form.bound = true;
		form.texDay = term.tex.a;
		form.texNight = term.tex.b;
		form.constDay = term.con.a;
		form.constNight = term.con.b;
		form.texturePath = term.texture;
		form.approximate = ctx.approximate;
		if (term.texture.empty())
		{
			// No texture anywhere in the chain: the "texture" coefficients
			// multiply an implicit 1.
			form.constDay += form.texDay;
			form.constNight += form.texNight;
			form.texDay = math::Vector4::Zero;
			form.texNight = math::Vector4::Zero;
		}
		return form;
	}

	const MaterialGraphPin* MaterialGraph::FindPin(const std::string& nodeId, const std::string& pinId, MaterialGraphPinDirection direction) const
	{
		const auto* node = FindNode(nodeId);
		if (node == nullptr)
			return nullptr;

		const auto& pins = direction == MaterialGraphPinDirection::Input ? node->inputPins : node->outputPins;
		for (const auto& pin : pins)
		{
			if (pin.id == pinId)
				return &pin;
		}

		return nullptr;
	}

	void MaterialGraph::EnsureDefaultOutputBindings()
	{
		static const MaterialGraphOutputSemantic semantics[] =
		{
			MaterialGraphOutputSemantic::BaseColor,
			MaterialGraphOutputSemantic::Normal,
			MaterialGraphOutputSemantic::Roughness,
			MaterialGraphOutputSemantic::Metallic,
			MaterialGraphOutputSemantic::Emissive,
			MaterialGraphOutputSemantic::Opacity,
			MaterialGraphOutputSemantic::Smoothness
		};

		for (const auto semantic : semantics)
		{
			const auto it = std::find_if(outputs.begin(), outputs.end(),
				[semantic](const MaterialGraphOutputBinding& binding)
				{
					return binding.semantic == semantic;
				});

			if (it == outputs.end())
			{
				MaterialGraphOutputBinding b;
				b.semantic = semantic;
				outputs.push_back(std::move(b));
			}
		}

		// When the graph uses the unified PBR Output node (new layout), sync the
		// outputs vector from that node's input-pin connections. Each pin id
		// matches a semantic name (BaseColor, Normal, ...) so the mapping is
		// direct - we just look up which source node/pin feeds each PbrOutput
		// input pin and write that into the corresponding outputs binding.
		//
		// This makes the unified node the source of truth for new graphs while
		// the existing `outputs` array (and all the compiler code that walks it)
		// stays unchanged. Old graphs using the seven separate Output nodes
		// don't have a PbrOutput so this is a no-op for them.
		const MaterialGraphNode* pbrOut = FindPbrOutputNode();
		if (pbrOut != nullptr)
		{
			const auto pinNameToSemantic = [](const std::string& pinId) -> MaterialGraphOutputSemantic
			{
				MaterialGraphOutputSemantic s;
				if (MaterialGraph::ParseOutputSemantic(pinId, s))
					return s;
				return MaterialGraphOutputSemantic::BaseColor; // unreachable when pin ids match enum names
			};

			for (const auto& pin : pbrOut->inputPins)
			{
				MaterialGraphOutputSemantic semantic;
				if (!MaterialGraph::ParseOutputSemantic(pin.id, semantic))
					continue; // pin name isn't a semantic - skip (defensive)

				// Find the connection feeding this PbrOutput input pin.
				const auto connIt = std::find_if(connections.begin(), connections.end(),
					[&pbrOut, &pin](const MaterialGraphConnection& c)
					{
						return c.toNodeId == pbrOut->id && c.toPinId == pin.id;
					});

				// Find/create the outputs binding for this semantic.
				auto bindIt = std::find_if(outputs.begin(), outputs.end(),
					[semantic](const MaterialGraphOutputBinding& b)
					{
						return b.semantic == semantic;
					});
				if (bindIt == outputs.end())
				{
					MaterialGraphOutputBinding b;
					b.semantic = semantic;
					outputs.push_back(b);
					bindIt = outputs.end() - 1;
				}

				if (connIt != connections.end())
				{
					bindIt->nodeId = connIt->fromNodeId;
					bindIt->pinId  = connIt->fromPinId;
				}
				else
				{
					// Pin is unconnected. Clear so the compiler falls back to
					// the per-channel default (g_material.* values).
					bindIt->nodeId.clear();
					bindIt->pinId.clear();
				}
			}
		}
	}

	MaterialGraph MaterialGraph::CreateDefaultPbrGraph()
	{
		MaterialGraph graph;
		graph.version = kVersion;

		MaterialGraphNode albedo;
		albedo.id = "node_albedo";
		albedo.nodeType = MaterialGraphNodeType::VectorConstant;
		albedo.displayName = "Base Color";
		albedo.position = math::Vector2(80.0f, 80.0f);
		albedo.vectorValue = math::Vector4(1.0f, 1.0f, 1.0f, 1.0f);
		albedo.outputPins.push_back({ "out", "Out", MaterialGraphValueType::Vector4, MaterialGraphPinDirection::Output });
		graph.nodes.push_back(albedo);

		MaterialGraphNode normal;
		normal.id = "node_normal";
		normal.nodeType = MaterialGraphNodeType::VectorConstant;
		normal.displayName = "Normal";
		normal.position = math::Vector2(80.0f, 160.0f);
		normal.vectorValue = math::Vector4(0.5f, 0.5f, 1.0f, 1.0f);
		normal.outputPins.push_back({ "out", "Out", MaterialGraphValueType::Vector4, MaterialGraphPinDirection::Output });
		graph.nodes.push_back(normal);

		MaterialGraphNode roughness;
		roughness.id = "node_roughness";
		roughness.nodeType = MaterialGraphNodeType::ScalarConstant;
		roughness.displayName = "Roughness";
		roughness.position = math::Vector2(80.0f, 240.0f);
		roughness.scalarValue = 0.5f;
		roughness.outputPins.push_back({ "out", "Out", MaterialGraphValueType::Scalar, MaterialGraphPinDirection::Output });
		graph.nodes.push_back(roughness);

		MaterialGraphNode metallic;
		metallic.id = "node_metallic";
		metallic.nodeType = MaterialGraphNodeType::ScalarConstant;
		metallic.displayName = "Metallic";
		metallic.position = math::Vector2(80.0f, 320.0f);
		metallic.scalarValue = 0.0f;
		metallic.outputPins.push_back({ "out", "Out", MaterialGraphValueType::Scalar, MaterialGraphPinDirection::Output });
		graph.nodes.push_back(metallic);

		MaterialGraphNode emissive;
		emissive.id = "node_emissive";
		emissive.nodeType = MaterialGraphNodeType::VectorConstant;
		emissive.displayName = "Emissive";
		emissive.position = math::Vector2(80.0f, 400.0f);
		emissive.vectorValue = math::Vector4(0.0f, 0.0f, 0.0f, 0.0f);
		emissive.outputPins.push_back({ "out", "Out", MaterialGraphValueType::Vector4, MaterialGraphPinDirection::Output });
		graph.nodes.push_back(emissive);

		MaterialGraphNode opacity;
		opacity.id = "node_opacity";
		opacity.nodeType = MaterialGraphNodeType::ScalarConstant;
		opacity.displayName = "Opacity";
		opacity.position = math::Vector2(80.0f, 480.0f);
		opacity.scalarValue = 1.0f;
		opacity.outputPins.push_back({ "out", "Out", MaterialGraphValueType::Scalar, MaterialGraphPinDirection::Output });
		graph.nodes.push_back(opacity);

		MaterialGraphNode smoothness;
		smoothness.id = "node_smoothness";
		smoothness.nodeType = MaterialGraphNodeType::ScalarConstant;
		smoothness.displayName = "Smoothness";
		smoothness.position = math::Vector2(80.0f, 560.0f);
		smoothness.scalarValue = 0.0f;
		smoothness.outputPins.push_back({ "out", "Out", MaterialGraphValueType::Scalar, MaterialGraphPinDirection::Output });
		graph.nodes.push_back(smoothness);

		auto makeOutputNode = [](const char* id, const char* label, const math::Vector2& pos, MaterialGraphValueType inType)
		{
			MaterialGraphNode node;
			node.id = id;
			node.nodeType = MaterialGraphNodeType::Output;
			node.displayName = label;
			node.position = pos;
			node.inputPins.push_back({ "In", "In", inType, MaterialGraphPinDirection::Input });
			return node;
		};

		// Unified PBR Output node. Replaces the seven output_* stubs of the v1
		// graph layout - one node with seven input pins instead of seven
		// terminal nodes. Connections from the source constant nodes go to the
		// matching pin (pin id == semantic name) so the compiler can resolve
		// the PbrOutput's inputs directly without going via graph.outputs.
		graph.nodes.push_back(CreatePbrOutputNode("output_pbr", math::Vector2(620.0f, 300.0f)));

		graph.connections =
		{
			{ "node_albedo",     "out", "output_pbr", "BaseColor"  },
			{ "node_normal",     "out", "output_pbr", "Normal"     },
			{ "node_roughness",  "out", "output_pbr", "Roughness"  },
			{ "node_metallic",   "out", "output_pbr", "Metallic"   },
			{ "node_emissive",   "out", "output_pbr", "Emissive"   },
			{ "node_opacity",    "out", "output_pbr", "Opacity"    },
			{ "node_smoothness", "out", "output_pbr", "Smoothness" }
		};

		graph.outputs =
		{
			{ MaterialGraphOutputSemantic::BaseColor, "node_albedo", "out" },
			{ MaterialGraphOutputSemantic::Normal, "node_normal", "out" },
			{ MaterialGraphOutputSemantic::Roughness, "node_roughness", "out" },
			{ MaterialGraphOutputSemantic::Metallic, "node_metallic", "out" },
			{ MaterialGraphOutputSemantic::Emissive, "node_emissive", "out" },
			{ MaterialGraphOutputSemantic::Opacity, "node_opacity", "out" },
			{ MaterialGraphOutputSemantic::Smoothness, "node_smoothness", "out" }
		};

		return graph;
	}

	MaterialGraph MaterialGraph::CreateFromStandardMaterial(const Material& material)
	{
		// Originally a private helper inside MaterialGraphDialog.cpp; promoted to
		// MaterialGraph so the AssetExplorer's "Convert to material graph" context
		// menu can call it without having to open the graph dialog first.

		MaterialGraph graph;
		graph.version = kVersion;

		auto makeNode = [](const std::string& id, MaterialGraphNodeType type, const std::string& name, const math::Vector2& position)
		{
			MaterialGraphNode node;
			node.id = id;
			node.nodeType = type;
			node.displayName = name;
			node.position = position;
			return node;
		};

		auto addConnection = [&graph](const std::string& fromNode, const std::string& fromPin, const std::string& toNode, const std::string& toPin)
		{
			graph.connections.push_back({ fromNode, fromPin, toNode, toPin });
		};

		// Pin id must be "Out" (capital) to match the connections authored below
		// and the pins the dialog's BuildOutputPins creates - a lowercase "out"
		// here leaves the graph with connections the validator rejects as broken
		// ("Broken connection 'node_x:Out'"), which made every promoted material
		// with a constant-driven channel fail to compile.
		auto addVectorConstant = [&](const char* id, const char* label, const math::Vector2& pos, const math::Vector4& value)
		{
			auto node = makeNode(id, MaterialGraphNodeType::VectorConstant, label, pos);
			node.vectorValue = value;
			node.outputPins.push_back({ "Out", "Out", MaterialGraphValueType::Vector4, MaterialGraphPinDirection::Output });
			graph.nodes.push_back(std::move(node));
		};

		auto addScalarConstant = [&](const char* id, const char* label, const math::Vector2& pos, float value)
		{
			auto node = makeNode(id, MaterialGraphNodeType::ScalarConstant, label, pos);
			node.scalarValue = value;
			node.outputPins.push_back({ "Out", "Out", MaterialGraphValueType::Scalar, MaterialGraphPinDirection::Output });
			graph.nodes.push_back(std::move(node));
		};

		// Registers a named parameter definition alongside a parameter node.
		// Required whenever a node gets a parameterName: the compiler treats a
		// named parameter with no matching graph.parameters entry as the error
		// "Parameter 'X' is not defined". Named parameters are what make a
		// promoted graph INSTANTIABLE - instance materials can only override
		// named parameters, so the old promote output (all names empty) produced
		// parents whose instances were completely uneditable.
		auto defineParameter = [&graph](const std::string& name, MaterialGraphValueType type, const math::Vector4& vec, const fs::path& texPath)
		{
			MaterialGraphParameter p;
			p.name = name;
			p.valueType = type;
			p.vectorValue = vec;
			p.texturePath = texPath;
			p.isExposed = true;
			graph.parameters.push_back(std::move(p));
		};

		// Builds a TextureParameter (+ optional NormalMap or TextureSample) chain
		// for one of the standard material's bound texture slots. Returns the node
		// id whose "Out" pin should be wired to the corresponding output node, or
		// empty if the material has no texture bound for that slot (caller falls
		// back to a Vector/Scalar constant in that case).
		auto addTextureChain = [&](MaterialTexture textureType, const char* paramId, const char* sampleId, const char* label, const char* paramName, const math::Vector2& pos, bool useNormalMap) -> std::string
		{
			const auto texture = material.GetTexture(textureType);
			if (!texture)
				return {};

			auto textureNode = makeNode(paramId, MaterialGraphNodeType::TextureParameter, label, pos);
			textureNode.texturePath = texture->GetFileSystemPath();
			textureNode.parameterName = paramName;
			textureNode.outputPins.push_back({ "Out", "Out", MaterialGraphValueType::Texture2D, MaterialGraphPinDirection::Output });
			defineParameter(paramName, MaterialGraphValueType::Texture2D, math::Vector4::One, textureNode.texturePath);
			graph.nodes.push_back(std::move(textureNode));

			if (useNormalMap)
			{
				auto normalNode = makeNode(sampleId, MaterialGraphNodeType::NormalMap, "NormalMap", pos + math::Vector2(180.0f, 0.0f));
				normalNode.inputPins.push_back({ "Normal", "Normal", MaterialGraphValueType::Texture2D, MaterialGraphPinDirection::Input });
				normalNode.outputPins.push_back({ "Out", "Out", MaterialGraphValueType::Vector4, MaterialGraphPinDirection::Output });
				graph.nodes.push_back(std::move(normalNode));
				addConnection(paramId, "Out", sampleId, "Normal");
			}
			else
			{
				auto sampleNode = makeNode(sampleId, MaterialGraphNodeType::TextureSample, "TextureSample", pos + math::Vector2(180.0f, 0.0f));
				sampleNode.inputPins.push_back({ "Tex", "Tex", MaterialGraphValueType::Texture2D, MaterialGraphPinDirection::Input });
				sampleNode.inputPins.push_back({ "UV", "UV", MaterialGraphValueType::UV, MaterialGraphPinDirection::Input });
				sampleNode.outputPins.push_back({ "Out", "Out", MaterialGraphValueType::Vector4, MaterialGraphPinDirection::Output });
				graph.nodes.push_back(std::move(sampleNode));
				addConnection(paramId, "Out", sampleId, "Tex");
			}

			return sampleId;
		};

		// Pre-multiply emissive by the alpha-channel strength so the graph encodes
		// the same lit emission the standard material was producing.
		const math::Vector3 emissive(
			material._properties.emissiveColour.x * material._properties.emissiveColour.w,
			material._properties.emissiveColour.y * material._properties.emissiveColour.w,
			material._properties.emissiveColour.z * material._properties.emissiveColour.w);

		std::string baseColorSource = addTextureChain(MaterialTexture::Albedo, "node_albedo_tex", "node_albedo_sample", "Albedo Texture", "AlbedoTexture", math::Vector2(40.0f, 60.0f), false);
		if (baseColorSource.empty())
		{
			addVectorConstant("node_albedo", "Base Color", math::Vector2(80.0f, 80.0f), material._properties.diffuseColour);
			baseColorSource = "node_albedo";
		}

		// Normal is special: when the source material has no normal map, leave
		// the Normal output unwired so the compiler falls back to the
		// geometry-interpolated input.normal. Seeding a VectorConstant default
		// here would silently override the geometry normal with a constant
		// (treated as a tangent-space normal, decoded + multiplied by TBN, then
		// applied per-pixel) - which a (0.5, 0.5, 1.0) flat-tangent value
		// happens to approximate, but any user who edits the constant gets
		// instant lighting breakage. Disconnected = "use the surface".
		const std::string normalSource = addTextureChain(MaterialTexture::Normal, "node_normal_tex", "node_normal_map", "Normal Texture", "NormalTexture", math::Vector2(40.0f, 150.0f), true);

		std::string roughnessSource = addTextureChain(MaterialTexture::Roughness, "node_roughness_tex", "node_roughness_sample", "Roughness Texture", "RoughnessTexture", math::Vector2(40.0f, 230.0f), false);
		if (roughnessSource.empty())
		{
			addScalarConstant("node_roughness", "Roughness", math::Vector2(80.0f, 240.0f), material._properties.roughnessFactor);
			roughnessSource = "node_roughness";
		}

		std::string metallicSource = addTextureChain(MaterialTexture::Metallic, "node_metallic_tex", "node_metallic_sample", "Metallic Texture", "MetallicTexture", math::Vector2(40.0f, 310.0f), false);
		if (metallicSource.empty())
		{
			addScalarConstant("node_metallic", "Metallic", math::Vector2(80.0f, 320.0f), material._properties.metallicFactor);
			metallicSource = "node_metallic";
		}

		// Emission is special - the standard DefaultPixel shader gates emission on
		// emissiveColour.a (strength), so a material with an emission texture bound
		// but strength=0 produces no emission. The naive conversion that just wires
		// TextureSample.Out -> Emissive ignored this and dumped the raw texture as
		// emission, which (because emission is added on top of the lit albedo and
		// bypasses lighting) showed up as "fully bright / unlit" surfaces on any
		// material whose Emission slot was filled by a Simplygon-style bulk importer
		// even when the author never intended emission. We now mirror the standard
		// shader exactly: TextureSample * (tint.rgb * strength) -> Emissive.
		std::string emissiveSource;
		const std::string emissiveTextureSourceId = addTextureChain(MaterialTexture::Emission, "node_emissive_tex", "node_emissive_sample", "Emission Texture", "EmissionTexture", math::Vector2(40.0f, 390.0f), false);
		if (!emissiveTextureSourceId.empty())
		{
			// Tint+strength; equivalent to g_material.emissiveColour.rgb *
			// emissiveColour.a in DefaultPixel.shader. Stored as a Vector4 with
			// alpha=1 so the Multiply downstream doesn't accidentally zero the .a.
			// A NAMED VectorParameter (not a constant) so instances can override
			// emissive tint/strength per instance - the flagship instancing use
			// case ("same base material, this one glows").
			{
				auto tintNode = makeNode("node_emissive_tint", MaterialGraphNodeType::VectorParameter, "Emission Tint", math::Vector2(40.0f, 420.0f));
				tintNode.parameterName = "EmissiveTint";
				tintNode.vectorValue = math::Vector4(emissive.x, emissive.y, emissive.z, 1.0f);
				tintNode.outputPins.push_back({ "Out", "Out", MaterialGraphValueType::Vector4, MaterialGraphPinDirection::Output });
				defineParameter("EmissiveTint", MaterialGraphValueType::Vector4, tintNode.vectorValue, {});
				graph.nodes.push_back(std::move(tintNode));
			}

			auto multiplyNode = makeNode("node_emissive_mul", MaterialGraphNodeType::Multiply, "Emission * Tint", math::Vector2(260.0f, 405.0f));
			multiplyNode.inputPins.push_back({ "A", "A", MaterialGraphValueType::Vector4, MaterialGraphPinDirection::Input });
			multiplyNode.inputPins.push_back({ "B", "B", MaterialGraphValueType::Vector4, MaterialGraphPinDirection::Input });
			multiplyNode.outputPins.push_back({ "Out", "Out", MaterialGraphValueType::Vector4, MaterialGraphPinDirection::Output });
			graph.nodes.push_back(std::move(multiplyNode));

			addConnection(emissiveTextureSourceId, "Out", "node_emissive_mul", "A");
			addConnection("node_emissive_tint", "Out", "node_emissive_mul", "B");
			emissiveSource = "node_emissive_mul";
		}
		else
		{
			// Named parameter for the same reason as EmissiveTint above.
			auto emissiveNode = makeNode("node_emissive", MaterialGraphNodeType::VectorParameter, "Emissive", math::Vector2(80.0f, 400.0f));
			emissiveNode.parameterName = "EmissiveColor";
			emissiveNode.vectorValue = math::Vector4(emissive.x, emissive.y, emissive.z, 1.0f);
			emissiveNode.outputPins.push_back({ "Out", "Out", MaterialGraphValueType::Vector4, MaterialGraphPinDirection::Output });
			defineParameter("EmissiveColor", MaterialGraphValueType::Vector4, emissiveNode.vectorValue, {});
			graph.nodes.push_back(std::move(emissiveNode));
			emissiveSource = "node_emissive";
		}

		std::string opacitySource = addTextureChain(MaterialTexture::Opacity, "node_opacity_tex", "node_opacity_sample", "Opacity Texture", "OpacityTexture", math::Vector2(40.0f, 470.0f), false);
		if (opacitySource.empty())
		{
			addScalarConstant("node_opacity", "Opacity", math::Vector2(80.0f, 480.0f), 1.0f);
			opacitySource = "node_opacity";
		}

		// No texture-slot equivalent for smoothness on the standard-material side,
		// so always seed from the scalar field. Users can wire up a TextureSample
		// chain manually in the graph editor after conversion.
		addScalarConstant("node_smoothness", "Smoothness", math::Vector2(80.0f, 560.0f), material._properties.smoothness);
		const std::string smoothnessSource = "node_smoothness";

		// Use the unified PBR Output node (new layout) rather than seven separate
		// output_* stubs. Connections wire each source to the matching input pin
		// (pin id matches the semantic name).
		graph.nodes.push_back(MaterialGraph::CreatePbrOutputNode("output_pbr", math::Vector2(620.0f, 300.0f)));

		addConnection(baseColorSource, "Out", "output_pbr", "BaseColor");
		if (!normalSource.empty())
			addConnection(normalSource, "Out", "output_pbr", "Normal");
		addConnection(roughnessSource, "Out", "output_pbr", "Roughness");
		addConnection(metallicSource, "Out", "output_pbr", "Metallic");
		addConnection(emissiveSource, "Out", "output_pbr", "Emissive");
		addConnection(opacitySource, "Out", "output_pbr", "Opacity");
		addConnection(smoothnessSource, "Out", "output_pbr", "Smoothness");

		// Seed the PbrOutput node's per-material constants from the standard
		// material's existing properties so a converted graph renders the same
		// as the source material on first compile.
		{
			auto& p = graph.nodes.back().pbrOutputProperties;
			p.hasTransparency   = material._properties.hasTransparency;
			p.materialModel     = material._properties.materialModel;
			p.modelParams       = material._properties.modelParams;
			p.rainDripIntensity = material._properties.rainDripIntensity;
			p.affectsGI         = material.GetAffectsGI() ? 1 : 0;
			p.emissiveAffectsGI = material.GetEmissiveAffectsGI() ? 1 : 0;
			p.receivesSnow      = material.GetReceivesSnow() ? 1 : 0;
			p.windSwayParams    = material._properties.windSwayParams;
			p.depthState        = material.GetDepthState();
			p.blendState        = material.GetBlendState();
			p.cullMode          = material.GetCullMode();
			p.materialFormat    = material.GetFormat();
			p.cullDistance      = material.GetCullDistance();
		}

		// graph.outputs left empty here - EnsureDefaultOutputBindings() (called by
		// the dialog / loader on first use) will derive it from the PbrOutput's
		// pin connections.
		graph.EnsureDefaultOutputBindings();

		return graph;
	}

	bool MaterialGraph::ParseValueType(const std::string& text, MaterialGraphValueType& outType)
	{
		if (text == kTypeScalar) { outType = MaterialGraphValueType::Scalar; return true; }
		if (text == kTypeVec2) { outType = MaterialGraphValueType::Vector2; return true; }
		if (text == kTypeVec3) { outType = MaterialGraphValueType::Vector3; return true; }
		if (text == kTypeVec4) { outType = MaterialGraphValueType::Vector4; return true; }
		if (text == kTypeTex2D) { outType = MaterialGraphValueType::Texture2D; return true; }
		if (text == kTypeUv) { outType = MaterialGraphValueType::UV; return true; }
		return false;
	}

	const char* MaterialGraph::ValueTypeToString(MaterialGraphValueType type)
	{
		switch (type)
		{
		default:
		case MaterialGraphValueType::Scalar: return kTypeScalar;
		case MaterialGraphValueType::Vector2: return kTypeVec2;
		case MaterialGraphValueType::Vector3: return kTypeVec3;
		case MaterialGraphValueType::Vector4: return kTypeVec4;
		case MaterialGraphValueType::Texture2D: return kTypeTex2D;
		case MaterialGraphValueType::UV: return kTypeUv;
		}
	}

	bool MaterialGraph::ParseNodeType(const std::string& text, MaterialGraphNodeType& outType)
	{
		if (text == "Output") { outType = MaterialGraphNodeType::Output; return true; }
		if (text == "ScalarConstant") { outType = MaterialGraphNodeType::ScalarConstant; return true; }
		if (text == "VectorConstant") { outType = MaterialGraphNodeType::VectorConstant; return true; }
		if (text == "TextureSample") { outType = MaterialGraphNodeType::TextureSample; return true; }
		if (text == "TexCoord") { outType = MaterialGraphNodeType::TexCoord; return true; }
		if (text == "Add") { outType = MaterialGraphNodeType::Add; return true; }
		if (text == "Multiply") { outType = MaterialGraphNodeType::Multiply; return true; }
		if (text == "Lerp") { outType = MaterialGraphNodeType::Lerp; return true; }
		if (text == "OneMinus") { outType = MaterialGraphNodeType::OneMinus; return true; }
		if (text == "NormalMap") { outType = MaterialGraphNodeType::NormalMap; return true; }
		if (text == "ScalarParameter") { outType = MaterialGraphNodeType::ScalarParameter; return true; }
		if (text == "VectorParameter") { outType = MaterialGraphNodeType::VectorParameter; return true; }
		if (text == "TextureParameter") { outType = MaterialGraphNodeType::TextureParameter; return true; }
		if (text == "WeatherScalar") { outType = MaterialGraphNodeType::WeatherScalar; return true; }
		if (text == "WeatherVector") { outType = MaterialGraphNodeType::WeatherVector; return true; }
		if (text == "PbrOutput") { outType = MaterialGraphNodeType::PbrOutput; return true; }
		return false;
	}

	const char* MaterialGraph::NodeTypeToString(MaterialGraphNodeType type)
	{
		switch (type)
		{
		default:
		case MaterialGraphNodeType::Output: return "Output";
		case MaterialGraphNodeType::ScalarConstant: return "ScalarConstant";
		case MaterialGraphNodeType::VectorConstant: return "VectorConstant";
		case MaterialGraphNodeType::TextureSample: return "TextureSample";
		case MaterialGraphNodeType::TexCoord: return "TexCoord";
		case MaterialGraphNodeType::Add: return "Add";
		case MaterialGraphNodeType::Multiply: return "Multiply";
		case MaterialGraphNodeType::Lerp: return "Lerp";
		case MaterialGraphNodeType::OneMinus: return "OneMinus";
		case MaterialGraphNodeType::NormalMap: return "NormalMap";
		case MaterialGraphNodeType::ScalarParameter: return "ScalarParameter";
		case MaterialGraphNodeType::VectorParameter: return "VectorParameter";
		case MaterialGraphNodeType::TextureParameter: return "TextureParameter";
		case MaterialGraphNodeType::WeatherScalar: return "WeatherScalar";
		case MaterialGraphNodeType::WeatherVector: return "WeatherVector";
		case MaterialGraphNodeType::PbrOutput: return "PbrOutput";
		}
	}

	bool MaterialGraph::ParseOutputSemantic(const std::string& text, MaterialGraphOutputSemantic& outSemantic)
	{
		if (text == "BaseColor") { outSemantic = MaterialGraphOutputSemantic::BaseColor; return true; }
		if (text == "Normal") { outSemantic = MaterialGraphOutputSemantic::Normal; return true; }
		if (text == "Roughness") { outSemantic = MaterialGraphOutputSemantic::Roughness; return true; }
		if (text == "Metallic") { outSemantic = MaterialGraphOutputSemantic::Metallic; return true; }
		if (text == "Emissive") { outSemantic = MaterialGraphOutputSemantic::Emissive; return true; }
		if (text == "Opacity") { outSemantic = MaterialGraphOutputSemantic::Opacity; return true; }
		if (text == "Smoothness") { outSemantic = MaterialGraphOutputSemantic::Smoothness; return true; }
		return false;
	}

	const char* MaterialGraph::OutputSemanticToString(MaterialGraphOutputSemantic semantic)
	{
		switch (semantic)
		{
		default:
		case MaterialGraphOutputSemantic::BaseColor: return "BaseColor";
		case MaterialGraphOutputSemantic::Normal: return "Normal";
		case MaterialGraphOutputSemantic::Roughness: return "Roughness";
		case MaterialGraphOutputSemantic::Metallic: return "Metallic";
		case MaterialGraphOutputSemantic::Emissive: return "Emissive";
		case MaterialGraphOutputSemantic::Opacity: return "Opacity";
		case MaterialGraphOutputSemantic::Smoothness: return "Smoothness";
		}
	}

	void MaterialGraph::Serialize(json& graphJson, const MaterialGraph& graph)
	{
		graphJson["version"] = graph.version;
		graphJson["nodes"] = json::array();
		graphJson["connections"] = json::array();
		graphJson["outputs"] = json::array();
		graphJson["parameters"] = json::array();

		for (const auto& node : graph.nodes)
		{
			auto& n = graphJson["nodes"].emplace_back();
			n["id"] = node.id;
			n["nodeType"] = NodeTypeToString(node.nodeType);
			n["displayName"] = node.displayName;
			n["position"] = { node.position.x, node.position.y };
			n["scalarValue"] = node.scalarValue;
			n["vectorValue"] = { node.vectorValue.x, node.vectorValue.y, node.vectorValue.z, node.vectorValue.w };
			n["texturePath"] = node.texturePath.generic_string();
			n["parameterName"] = node.parameterName;
			n["isExposedParameter"] = node.isExposedParameter;

			n["inputPins"] = json::array();
			for (const auto& pin : node.inputPins)
			{
				n["inputPins"].push_back(
					{
						{ "id", pin.id },
						{ "name", pin.name },
						{ "valueType", ValueTypeToString(pin.valueType) }
					});
			}

			n["outputPins"] = json::array();
			for (const auto& pin : node.outputPins)
			{
				n["outputPins"].push_back(
					{
						{ "id", pin.id },
						{ "name", pin.name },
						{ "valueType", ValueTypeToString(pin.valueType) }
					});
			}

			// PbrOutput node properties. Round-trip the per-material constants
			// the unified PBR output exposes (render state, model selection,
			// rain-drip intensity, etc.). Stored under a "pbrOutput" sub-object
			// so old graphs that don't have one still deserialise cleanly.
			if (node.nodeType == MaterialGraphNodeType::PbrOutput)
			{
				const auto& p = node.pbrOutputProperties;
				n["pbrOutput"] = {
					{ "hasTransparency", p.hasTransparency },
					{ "materialModel", p.materialModel },
					{ "modelParams", { p.modelParams.x, p.modelParams.y, p.modelParams.z, p.modelParams.w } },
					{ "rainDripIntensity", p.rainDripIntensity },
					{ "affectsGI", p.affectsGI },
				{ "receivesSnow", p.receivesSnow },
					{ "windSwayParams", { p.windSwayParams.x, p.windSwayParams.y, p.windSwayParams.z, p.windSwayParams.w } },
					{ "emissiveAffectsGI", p.emissiveAffectsGI },
					{ "depthState", static_cast<int>(p.depthState) },
					{ "blendState", static_cast<int>(p.blendState) },
					{ "cullMode", static_cast<int>(p.cullMode) },
					{ "materialFormat", static_cast<int>(p.materialFormat) },
					{ "cullDistance", p.cullDistance }
				};
			}
		}

		for (const auto& connection : graph.connections)
		{
			graphJson["connections"].push_back(
				{
					{ "fromNodeId", connection.fromNodeId },
					{ "fromPinId", connection.fromPinId },
					{ "toNodeId", connection.toNodeId },
					{ "toPinId", connection.toPinId }
				});
		}

		for (const auto& output : graph.outputs)
		{
			graphJson["outputs"].push_back(
				{
					{ "semantic", OutputSemanticToString(output.semantic) },
					{ "nodeId", output.nodeId },
					{ "pinId", output.pinId }
				});
		}

		for (const auto& parameter : graph.parameters)
		{
			graphJson["parameters"].push_back(
				{
					{ "name", parameter.name },
					{ "valueType", ValueTypeToString(parameter.valueType) },
					{ "scalarValue", parameter.scalarValue },
					{ "vectorValue", { parameter.vectorValue.x, parameter.vectorValue.y, parameter.vectorValue.z, parameter.vectorValue.w } },
					{ "texturePath", parameter.texturePath.generic_string() },
					{ "isExposed", parameter.isExposed }
				});
		}
	}

	bool MaterialGraph::Deserialize(const json& graphJson, MaterialGraph& outGraph, std::vector<std::string>* errors)
	{
		outGraph = {};
		outGraph.version = graphJson.value("version", kVersion);

		if (const auto it = graphJson.find("nodes"); it != graphJson.end() && it->is_array())
		{
			for (const auto& n : *it)
			{
				MaterialGraphNode node;
				node.id = n.value("id", std::string());
				node.displayName = n.value("displayName", std::string());
				node.scalarValue = n.value("scalarValue", 0.0f);
				node.parameterName = n.value("parameterName", std::string());
				node.texturePath = n.value("texturePath", std::string());
				node.isExposedParameter = n.value("isExposedParameter", true);

				if (const auto typeStr = n.value("nodeType", std::string()); !ParseNodeType(typeStr, node.nodeType))
				{
					if (errors != nullptr)
						errors->push_back(std::format("Unknown nodeType '{}'", typeStr));
					continue;
				}

				const auto pos = n.find("position");
				if (pos != n.end() && pos->is_array() && pos->size() >= 2)
				{
					node.position.x = (*pos)[0].get<float>();
					node.position.y = (*pos)[1].get<float>();
				}

				const auto vec = n.find("vectorValue");
				if (vec != n.end() && vec->is_array() && vec->size() >= 4)
				{
					node.vectorValue.x = (*vec)[0].get<float>();
					node.vectorValue.y = (*vec)[1].get<float>();
					node.vectorValue.z = (*vec)[2].get<float>();
					node.vectorValue.w = (*vec)[3].get<float>();
				}

				const auto parsePins = [](const json& pinArray, MaterialGraphPinDirection direction, std::vector<MaterialGraphPin>& outPins)
				{
					if (!pinArray.is_array())
						return;

					for (const auto& p : pinArray)
					{
						MaterialGraphPin pin;
						pin.id = p.value("id", std::string());
						pin.name = p.value("name", std::string());
						pin.direction = direction;
						MaterialGraph::ParseValueType(p.value("valueType", std::string("Scalar")), pin.valueType);
						outPins.push_back(std::move(pin));
					}
				};

				if (const auto pins = n.find("inputPins"); pins != n.end())
					parsePins(*pins, MaterialGraphPinDirection::Input, node.inputPins);
				if (const auto pins = n.find("outputPins"); pins != n.end())
					parsePins(*pins, MaterialGraphPinDirection::Output, node.outputPins);

				// PbrOutput per-material constants. Sub-object only present on
				// the unified output node; older graphs and non-PbrOutput nodes
				// just get default-constructed properties.
				if (node.nodeType == MaterialGraphNodeType::PbrOutput)
				{
					if (const auto poIt = n.find("pbrOutput"); poIt != n.end() && poIt->is_object())
					{
						auto& p = node.pbrOutputProperties;
						p.hasTransparency    = poIt->value("hasTransparency", 0);
						p.materialModel      = poIt->value("materialModel", 0);
						p.rainDripIntensity  = poIt->value("rainDripIntensity", 0.0f);
						p.affectsGI          = poIt->value("affectsGI", 1);
					p.receivesSnow       = poIt->value("receivesSnow", 0);
						p.emissiveAffectsGI  = poIt->value("emissiveAffectsGI", 0);
						p.depthState         = static_cast<DepthBufferState>(poIt->value("depthState",     static_cast<int>(DepthBufferState::DepthDefault)));
						p.blendState         = static_cast<BlendState>(       poIt->value("blendState",     static_cast<int>(BlendState::Opaque)));
						p.cullMode           = static_cast<CullingMode>(      poIt->value("cullMode",       static_cast<int>(CullingMode::BackFace)));
						p.materialFormat     = static_cast<MaterialFormat>(   poIt->value("materialFormat", static_cast<int>(MaterialFormat::None)));
						p.cullDistance       = poIt->value("cullDistance", 0.0f);
						if (const auto mp = poIt->find("modelParams"); mp != poIt->end() && mp->is_array() && mp->size() >= 4)
						{
							p.modelParams.x = (*mp)[0].get<float>();
							p.modelParams.y = (*mp)[1].get<float>();
							p.modelParams.z = (*mp)[2].get<float>();
							p.modelParams.w = (*mp)[3].get<float>();
						}
						if (const auto ws = poIt->find("windSwayParams"); ws != poIt->end() && ws->is_array() && ws->size() >= 4)
						{
							p.windSwayParams.x = (*ws)[0].get<float>();
							p.windSwayParams.y = (*ws)[1].get<float>();
							p.windSwayParams.z = (*ws)[2].get<float>();
							p.windSwayParams.w = (*ws)[3].get<float>();
						}
					}
				}

				outGraph.nodes.push_back(std::move(node));
			}
		}

		if (const auto it = graphJson.find("connections"); it != graphJson.end() && it->is_array())
		{
			for (const auto& c : *it)
			{
				MaterialGraphConnection connection;
				connection.fromNodeId = c.value("fromNodeId", std::string());
				connection.fromPinId = c.value("fromPinId", std::string());
				connection.toNodeId = c.value("toNodeId", std::string());
				connection.toPinId = c.value("toPinId", std::string());
				outGraph.connections.push_back(std::move(connection));
			}
		}

		if (const auto it = graphJson.find("outputs"); it != graphJson.end() && it->is_array())
		{
			for (const auto& o : *it)
			{
				MaterialGraphOutputBinding output;
				if (!ParseOutputSemantic(o.value("semantic", std::string()), output.semantic))
					continue;

				output.nodeId = o.value("nodeId", std::string());
				output.pinId = o.value("pinId", std::string());
				outGraph.outputs.push_back(std::move(output));
			}
		}

		if (const auto it = graphJson.find("parameters"); it != graphJson.end() && it->is_array())
		{
			for (const auto& p : *it)
			{
				MaterialGraphParameter parameter;
				parameter.name = p.value("name", std::string());
				parameter.scalarValue = p.value("scalarValue", 0.0f);
				parameter.texturePath = p.value("texturePath", std::string());
				parameter.isExposed = p.value("isExposed", true);
				ParseValueType(p.value("valueType", std::string("Scalar")), parameter.valueType);
				if (const auto vec = p.find("vectorValue"); vec != p.end() && vec->is_array() && vec->size() >= 4)
				{
					parameter.vectorValue = math::Vector4((*vec)[0].get<float>(), (*vec)[1].get<float>(), (*vec)[2].get<float>(), (*vec)[3].get<float>());
				}

				outGraph.parameters.push_back(std::move(parameter));
			}
		}

		// Self-heal pin-id drift. Promote-from-standard used to author connections
		// against pin id "Out" while the constant nodes it created carried "out",
		// so graphs saved by those builds fail validation with "Broken connection"
		// forever. If a connection's source pin doesn't resolve but the source
		// node has exactly one output pin, snap to it - unambiguous and covers any
		// single-output pin rename. (Input pins are left alone: nodes have several
		// and guessing would mis-wire.) Bindings are healed the same way; for
		// PbrOutput graphs EnsureDefaultOutputBindings below re-derives them from
		// the healed connections anyway.
		for (auto& connection : outGraph.connections)
		{
			if (outGraph.FindPin(connection.fromNodeId, connection.fromPinId, MaterialGraphPinDirection::Output) != nullptr)
				continue;

			const auto* fromNode = outGraph.FindNode(connection.fromNodeId);
			if (fromNode != nullptr && fromNode->outputPins.size() == 1)
				connection.fromPinId = fromNode->outputPins.front().id;
		}

		for (auto& output : outGraph.outputs)
		{
			if (output.nodeId.empty() ||
				outGraph.FindPin(output.nodeId, output.pinId, MaterialGraphPinDirection::Output) != nullptr)
				continue;

			const auto* fromNode = outGraph.FindNode(output.nodeId);
			if (fromNode != nullptr && fromNode->outputPins.size() == 1)
				output.pinId = fromNode->outputPins.front().id;
		}

		outGraph.EnsureDefaultOutputBindings();
		return true;
	}

	void MaterialGraph::SerializeInstance(json& instanceJson, const MaterialGraphInstanceData& instance)
	{
		instanceJson["parentMaterialPath"] = instance.parentMaterialPath.generic_string();
		instanceJson["overrides"] = json::array();

		for (const auto& overrideValue : instance.overrides)
		{
			instanceJson["overrides"].push_back(
				{
					{ "name", overrideValue.name },
					{ "valueType", ValueTypeToString(overrideValue.valueType) },
					{ "scalarValue", overrideValue.scalarValue },
					{ "vectorValue", { overrideValue.vectorValue.x, overrideValue.vectorValue.y, overrideValue.vectorValue.z, overrideValue.vectorValue.w } },
					{ "texturePath", overrideValue.texturePath.generic_string() }
				});
		}
	}

	bool MaterialGraph::DeserializeInstance(const json& instanceJson, MaterialGraphInstanceData& outInstance, std::vector<std::string>* errors)
	{
		(void)errors;
		outInstance = {};
		outInstance.parentMaterialPath = instanceJson.value("parentMaterialPath", std::string());
		if (const auto it = instanceJson.find("overrides"); it != instanceJson.end() && it->is_array())
		{
			for (const auto& item : *it)
			{
				MaterialGraphParameterOverride overrideValue;
				overrideValue.name = item.value("name", std::string());
				overrideValue.scalarValue = item.value("scalarValue", 0.0f);
				overrideValue.texturePath = item.value("texturePath", std::string());
				ParseValueType(item.value("valueType", std::string("Scalar")), overrideValue.valueType);

				if (const auto vec = item.find("vectorValue"); vec != item.end() && vec->is_array() && vec->size() >= 4)
				{
					overrideValue.vectorValue = math::Vector4((*vec)[0].get<float>(), (*vec)[1].get<float>(), (*vec)[2].get<float>(), (*vec)[3].get<float>());
				}

				outInstance.overrides.push_back(std::move(overrideValue));
			}
		}

		return true;
	}
}


float distance(const float4& p1, const float4& p2) {
	float dx = p2.x - p1.x;
	float dy = p2.y - p1.y;
	float dz = p2.z - p1.z;

	return sqrt(dx * dx + dy * dy + dz * dz);
}

float4 lerp3(const float4& a, const float4& b, float t) {
	return float4{
		a.x + t * (b.x - a.x),
		a.y + t * (b.y - a.y),
		a.z + t * (b.z - a.z),
		a.w // Сохраняем оригинальное значение w из первой точки
	};
}

float frac(float x) {
	return x - floor(x);
}

//float4 normalize(const float4& v) {
//	// Считаем длину вектора по формуле Пифагора
//	float length = ::std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
//
//	// Защита от деления на ноль (если вектор нулевой)
//	if (length < 0.00001f) {
//		return float4{ 0.0f, 0.0f, 0.0f, v.w };
//	}
//
//	// Возвращаем нормализованный вектор
//	return float4{
//		v.x / length,
//		v.y / length,
//		v.z / length,
//		v.w // Поле w оставляем оригинальным
//	};
//}

float4 cross(const float4& a, const float4& b) {
	return float4{
		a.y * b.z - a.z * b.y,
		a.z * b.x - a.x * b.z,
		a.x * b.y - a.y * b.x,
		0.0f // Для векторов направления w обычно равен 0
	};
}



namespace Object {

#define BoneLimit 256
#define DefaultBlendTime 0.35f

	// ============================================================
	// IMMUTABLE: Asset — общий на все экземпляры
	// ============================================================
	struct MeshAsset {
		bool loaded = false;

		// --- Immutable anim data ---
		struct ClipData {
			::std::string name;
			float duration = 0.0f;
			::std::vector<ConstBuf::gltfAnim::AnimationChannel> channels;
		};

		::std::vector<ConstBuf::gltfAnim::Joint> bindJoints;   // bind pose (name/parent/local/global/inverseBind)
		::std::vector<XMFLOAT4X4> bindLocal;
		::std::vector<ClipData> clips;

		float4 modelCenterScale = float4(0, 0, 0, 0);

		// --- Geometry ---
		ConstBuf::vertex* vArray = nullptr;
		ConstBuf::index* iArray = nullptr;

		uint32_t vertexCount = 0;
		uint32_t triangleCount = 0;

		ID3D11Buffer* pSBuffer[2] = { nullptr, nullptr };
		ID3D11ShaderResourceView* pSB_SRV[2] = { nullptr, nullptr };

		// ============================================================
		// Геометрия: создание буферов
		// ============================================================
		void CreateSB(int slot, int size, int count, auto& data)
		{
			if (pSBuffer[slot]) { pSBuffer[slot]->Release(); pSBuffer[slot] = nullptr; }
			if (pSB_SRV[slot]) { pSB_SRV[slot]->Release(); pSB_SRV[slot] = nullptr; }

			D3D11_SUBRESOURCE_DATA initData = {};
			initData.pSysMem = data;

			D3D11_BUFFER_DESC bufferDesc = {};
			bufferDesc.ByteWidth = size * count;
			bufferDesc.Usage = D3D11_USAGE_IMMUTABLE;
			bufferDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			bufferDesc.CPUAccessFlags = 0;
			bufferDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
			bufferDesc.StructureByteStride = size;

			device->CreateBuffer(&bufferDesc, &initData, &pSBuffer[slot]);

			D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
			srvDesc.Format = DXGI_FORMAT_UNKNOWN;
			srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
			srvDesc.Buffer.FirstElement = 0;
			srvDesc.Buffer.NumElements = count;

			device->CreateShaderResourceView(pSBuffer[slot], &srvDesc, &pSB_SRV[slot]);
		}

		void BindSB(int slot) const
		{
			context->VSSetShaderResources(slot, 1, &pSB_SRV[slot]);
		}

		void LoadToShaders() const {
			BindSB(0);
			BindSB(1);
		}

		// ============================================================
		// Загрузка скелета и клипов (immutable)
		// ============================================================
		inline int NodeIndex(ConstBuf::cgltf_data* data, const ConstBuf::cgltf_node* node) const
		{
			if (!node) return -1;
			return static_cast<int>(node - data->nodes);
		}

		inline int FindJointByName(const char* name) const
		{
			if (!name || !name[0]) return -1;
			for (size_t i = 0; i < bindJoints.size(); ++i)
				if (bindJoints[i].name == name) return static_cast<int>(i);
			return -1;
		}

		inline ::std::string CanonicalizeJointName(const ::std::string& name) const
		{
			if (name.size() > 4) {
				const size_t dot = name.size() - 4;
				if (name[dot] == '.' &&
					name[dot + 1] >= '0' && name[dot + 1] <= '9' &&
					name[dot + 2] >= '0' && name[dot + 2] <= '9' &&
					name[dot + 3] >= '0' && name[dot + 3] <= '9')
					return name.substr(0, dot);
			}
			return name;
		}

		inline int ResolveAnimationTargetJoint(ConstBuf::cgltf_data* data, ConstBuf::cgltf_node* node, bool remap) const
		{
			if (!remap) return NodeIndex(data, node);

			const int byName = FindJointByName(node ? node->name : nullptr);
			if (byName >= 0) return byName;

			if (node && node->name) {
				const ::std::string canonical = CanonicalizeJointName(node->name);
				for (size_t i = 0; i < bindJoints.size(); ++i)
					if (CanonicalizeJointName(bindJoints[i].name) == canonical)
						return static_cast<int>(i);
			}

			const int byIndex = NodeIndex(data, node);
			if (byIndex >= 0 && byIndex < static_cast<int>(bindJoints.size()))
				return byIndex;

			return -1;
		}

		inline XMMATRIX ReadNodeLocal(const ConstBuf::cgltf_node& node) const
		{
			if (node.has_matrix) {
				XMFLOAT4X4 m{};
				for (int r = 0; r < 4; ++r)
					for (int c = 0; c < 4; ++c)
						m.m[r][c] = node.matrix[r * 4 + c];
				return XMLoadFloat4x4(&m);
			}

			XMVECTOR translation = XMVectorZero();
			if (node.has_translation)
				translation = XMVectorSet(node.translation[0], node.translation[1], node.translation[2], 0.0f);

			XMVECTOR rotation = XMQuaternionIdentity();
			if (node.has_rotation)
				rotation = XMQuaternionNormalize(
					XMVectorSet(node.rotation[0], node.rotation[1], node.rotation[2], node.rotation[3]));

			XMVECTOR scale = XMVectorSet(1, 1, 1, 1);
			if (node.has_scale)
				scale = XMVectorSet(node.scale[0], node.scale[1], node.scale[2], 1.0f);

			return XMMatrixScalingFromVector(scale) *
				XMMatrixRotationQuaternion(rotation) *
				XMMatrixTranslationFromVector(translation);
		}

		inline void FillSkinDefaults(ConstBuf::vertex& out) const
		{
			out.joints = XMUINT4(0, 0, 0, 0);
			out.weights = XMFLOAT4(1.0f, 0.0f, 0.0f, 0.0f);
		}

		// Загрузка скелета в bindJoints (immutable)
		inline void ReadSkeleton(ConstBuf::cgltf_data* data)
		{
			bindJoints.clear();
			bindLocal.clear();

			bindJoints.resize(data->nodes_count);
			bindLocal.resize(data->nodes_count);

			for (ConstBuf::cgltf_size i = 0; i < data->nodes_count; ++i) {
				ConstBuf::cgltf_node& node = data->nodes[i];
				ConstBuf::gltfAnim::Joint& joint = bindJoints[i];
				joint.name = node.name ? node.name : "";
				joint.parent = -1;
				XMMATRIX local = ReadNodeLocal(node);
				XMStoreFloat4x4(&joint.local, local);
				XMStoreFloat4x4(&joint.global, local);
				XMStoreFloat4x4(&joint.inverseBind, XMMatrixIdentity());
				bindLocal[i] = joint.local;
			}

			for (ConstBuf::cgltf_size i = 0; i < data->nodes_count; ++i) {
				ConstBuf::cgltf_node& node = data->nodes[i];
				for (ConstBuf::cgltf_size c = 0; c < node.children_count; ++c) {
					const int child = NodeIndex(data, node.children[c]);
					if (child >= 0 && child < static_cast<int>(bindJoints.size()))
						bindJoints[child].parent = static_cast<int>(i);
				}
			}

			// global pose (упрощённо, без стека)
			for (size_t i = 0; i < bindJoints.size(); ++i) {
				const int p = bindJoints[i].parent;
				if (p < 0) bindJoints[i].global = bindJoints[i].local;
				else {
					const XMMATRIX parent = XMLoadFloat4x4(&bindJoints[p].global);
					const XMMATRIX local = XMLoadFloat4x4(&bindJoints[i].local);
					XMStoreFloat4x4(&bindJoints[i].global, local * parent);
				}
			}

			for (size_t i = 0; i < bindJoints.size(); ++i) {
				const XMMATRIX global = XMLoadFloat4x4(&bindJoints[i].global);
				XMStoreFloat4x4(&bindJoints[i].inverseBind, XMMatrixInverse(nullptr, global));
			}

			// Перезапись inverseBind из скина (если есть)
			if (data->skins_count > 0) {
				ConstBuf::cgltf_skin& skin = data->skins[0];
				if (skin.inverse_bind_matrices) {
					for (ConstBuf::cgltf_size i = 0; i < skin.joints_count; ++i) {
						const int nodeIndex = NodeIndex(data, skin.joints[i]);
						if (nodeIndex < 0 || nodeIndex >= static_cast<int>(bindJoints.size()))
							continue;

						float values[16]{};
						if (cgltf_accessor_read_float(skin.inverse_bind_matrices, i, values, 16)) {
							XMFLOAT4X4 ib{};
							for (int r = 0; r < 4; ++r)
								for (int c = 0; c < 4; ++c)
									ib.m[r][c] = values[r * 4 + c];
							bindJoints[nodeIndex].inverseBind = ib;
						}
					}
				}
			}
		}

		// Загрузка клипов (только ключи, без runtime полей)
		inline bool ReadAnimations(ConstBuf::cgltf_data* data, bool replaceExisting = true, bool remapToCurrentSkeleton = false)
		{
			if (replaceExisting) clips.clear();

			const size_t oldCount = clips.size();

			for (ConstBuf::cgltf_size ai = 0; ai < data->animations_count; ++ai) {
				ConstBuf::cgltf_animation& src = data->animations[ai];
				ClipData clip;
				clip.name = src.name ? src.name : "";

				for (ConstBuf::cgltf_size ci = 0; ci < src.channels_count; ++ci) {
					ConstBuf::cgltf_animation_channel& srcChannel = src.channels[ci];
					if (!srcChannel.sampler || !srcChannel.target_node) continue;

					ConstBuf::cgltf_animation_sampler& sampler = *srcChannel.sampler;
					if (!sampler.input || !sampler.output) continue;

					ConstBuf::gltfAnim::AnimationChannel channel;
					channel.joint = remapToCurrentSkeleton
						? ResolveAnimationTargetJoint(data, srcChannel.target_node, true)
						: ResolveAnimationTargetJoint(data, srcChannel.target_node, false);
					if (channel.joint < 0) continue;

					channel.path = srcChannel.target_path;
					channel.times.resize(sampler.input->count);

					for (ConstBuf::cgltf_size i = 0; i < sampler.input->count; ++i) {
						float value = 0.0f;
						ConstBuf::cgltf_accessor_read_float(sampler.input, i, &value, 1);
						channel.times[i] = value;
						clip.duration = (::std::max)(clip.duration, value);
					}

					const bool isRotation = channel.path == ConstBuf::cgltf_animation_path_type_rotation;
					const bool isCubicSpline = sampler.interpolation == ConstBuf::cgltf_interpolation_type_cubic_spline;
					channel.values.resize(channel.times.size());

					for (size_t i = 0; i < channel.times.size(); ++i) {
						ConstBuf::cgltf_size sampleIndex = isCubicSpline
							? static_cast<ConstBuf::cgltf_size>(i * 3 + 1)
							: static_cast<ConstBuf::cgltf_size>(i);
						if (sampleIndex >= sampler.output->count)
							sampleIndex = sampler.output->count - 1;

						float values[4]{ 0.0f, 0.0f, 0.0f, isRotation ? 1.0f : 0.0f };
						ConstBuf::cgltf_accessor_read_float(sampler.output, sampleIndex, values, isRotation ? 4 : 3);
						channel.values[i] = XMFLOAT4(values[0], values[1], values[2], values[3]);
					}

					clip.channels.push_back(::std::move(channel));
				}

				if (!clip.channels.empty())
					clips.push_back(::std::move(clip));
			}

			return clips.size() > oldCount;
		}

		inline bool LoadAnimationFile(const char* path, bool remapToCurrentSkeleton = true)
		{
			ConstBuf::cgltf_options opts{};
			ConstBuf::cgltf_data* data = nullptr;

			if (ConstBuf::cgltf_parse_file(&opts, path, &data) != ConstBuf::cgltf_result_success) {
				Log("Failed to parse file path: ");
				Log(path);
				Log("\n");
				return false;
			}

			if (ConstBuf::cgltf_load_buffers(&opts, data, path) != ConstBuf::cgltf_result_success)
			{
				Log("Failed to load buffers: ");
				Log(path);
				Log("\n");
				ConstBuf::cgltf_free(data);
				return false;
			}

			bool added = ReadAnimations(data, false, remapToCurrentSkeleton);
			ConstBuf::cgltf_free(data);

			Log("Animation ");
			Log(path);
			Log(" loaded successfully\n");

			return added;
		}

		// Загрузка геометрии
		bool LoadGeometry(const ::std::string& filename)
		{
			if (loaded) {
				Log("Error while loading model " + filename + ". This buffer is already loaded\n");
				return false;
			};

			ConstBuf::cgltf_options options = {};
			ConstBuf::cgltf_data* data = NULL;
			ConstBuf::cgltf_result result = cgltf_parse_file(&options, filename.c_str(), &data);
			if (result != ConstBuf::cgltf_result_success) {
				Log("cgltf error in LoadGeometry: %s\n", filename.c_str());
				return false;
			}

			if (cgltf_load_buffers(&options, data, filename.c_str()) != ConstBuf::cgltf_result_success) {
				ConstBuf::cgltf_free(data);
				return false;
			}

			ReadSkeleton(data);
			ReadAnimations(data);

			vertexCount = 0;
			triangleCount = 0;

			for (size_t i = 0; i < data->meshes_count; ++i) {
				ConstBuf::cgltf_mesh* mesh = &data->meshes[i];
				for (size_t j = 0; j < mesh->primitives_count; ++j) {
					ConstBuf::cgltf_primitive* prim = &mesh->primitives[j];

					for (size_t k = 0; k < prim->attributes_count; ++k) {
						if (prim->attributes[k].type == ConstBuf::cgltf_attribute_type_position) {
							vertexCount += prim->attributes[k].data->count;
							break;
						}
					}
					if (prim->indices) {
						triangleCount += (uint32_t)(prim->indices->count / 3);
					}
					else {
						for (size_t k = 0; k < prim->attributes_count; ++k) {
							if (prim->attributes[k].type == ConstBuf::cgltf_attribute_type_position) {
								triangleCount += (uint32_t)(prim->attributes[k].data->count / 3);
								break;
							}
						}
					}
				}
			}

			if (vArray) { delete[] vArray; vArray = nullptr; }
			if (iArray) { delete[] iArray; iArray = nullptr; }

			if (vertexCount == 0) { ConstBuf::cgltf_free(data); return false; }

			vArray = new ConstBuf::vertex[vertexCount];
			if (triangleCount > 0) iArray = new ConstBuf::index[triangleCount];

			size_t vertexOffset = 0;
			size_t indexOffset = 0;

			for (size_t i = 0; i < data->meshes_count; ++i) {
				ConstBuf::cgltf_mesh* mesh = &data->meshes[i];
				for (size_t j = 0; j < mesh->primitives_count; ++j) {
					ConstBuf::cgltf_primitive* prim = &mesh->primitives[j];
					size_t prim_vertex_count = 0;

					for (size_t k = 0; k < prim->attributes_count; ++k) {
						if (prim->attributes[k].type == ConstBuf::cgltf_attribute_type_position) {
							ConstBuf::cgltf_accessor* acc = prim->attributes[k].data;
							prim_vertex_count = acc->count;

							for (size_t v = 0; v < prim_vertex_count; ++v) {
								FillSkinDefaults(vArray[vertexOffset + v]);
								float position_element[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
								if (cgltf_accessor_read_float(acc, v, position_element, 4)) {
									vArray[vertexOffset + v].position = float4{
										position_element[0], position_element[1], position_element[2], (float)i
									};
								}
								else {
									vArray[vertexOffset + v].position = float4{ 0, 0, 0, 1 };
								}
							}
							break;
						}
					}

					for (size_t k = 0; k < prim->attributes_count; ++k) {
						ConstBuf::cgltf_attribute* attr = &prim->attributes[k];
						if (attr->type == ConstBuf::cgltf_attribute_type_joints) {
							ConstBuf::cgltf_accessor* acc = attr->data;
							for (size_t v = 0; v < acc->count && v < prim_vertex_count; ++v) {
								ConstBuf::cgltf_uint joints[4] = { 0, 0, 0, 0 };
								if (cgltf_accessor_read_uint(acc, v, joints, 4)) {
									XMUINT4 mapped(0, 0, 0, 0);
									for (int c = 0; c < 4; ++c) {
										uint32_t jointIndex = joints[c];
										if (data->skins_count > 0 && jointIndex < data->skins[0].joints_count)
											jointIndex = NodeIndex(data, data->skins[0].joints[jointIndex]);
										if (c == 0) mapped.x = jointIndex;
										else if (c == 1) mapped.y = jointIndex;
										else if (c == 2) mapped.z = jointIndex;
										else mapped.w = jointIndex;
									}
									vArray[vertexOffset + v].joints = mapped;
								}
							}
						}
						else if (attr->type == ConstBuf::cgltf_attribute_type_weights) {
							ConstBuf::cgltf_accessor* acc = attr->data;
							for (size_t v = 0; v < acc->count && v < prim_vertex_count; ++v) {
								float weights[4] = { 1.0f, 0, 0, 0 };
								if (ConstBuf::cgltf_accessor_read_float(acc, v, weights, 4)) {
									float sum = weights[0] + weights[1] + weights[2] + weights[3];
									if (sum > 0.000001f) {
										weights[0] /= sum; weights[1] /= sum;
										weights[2] /= sum; weights[3] /= sum;
									}
									vArray[vertexOffset + v].weights = XMFLOAT4(weights[0], weights[1], weights[2], weights[3]);
								}
							}
						}
					}

					if (prim->indices) {
						ConstBuf::cgltf_accessor* acc = prim->indices;
						char* buffer_base = (char*)acc->buffer_view->buffer->data;
						size_t total_offset = acc->buffer_view->offset + acc->offset;
						void* index_ptr = (void*)(buffer_base + total_offset);
						size_t stride = acc->buffer_view->stride;

						for (size_t idx = 0; idx < acc->count; ++idx) {
							uint32_t raw_index = 0;
							if (acc->component_type == ConstBuf::cgltf_component_type_r_16u)
								raw_index = *(uint16_t*)((char*)index_ptr + idx * (stride ? stride : sizeof(uint16_t)));
							else if (acc->component_type == ConstBuf::cgltf_component_type_r_32u)
								raw_index = *(uint32_t*)((char*)index_ptr + idx * (stride ? stride : sizeof(uint32_t)));
							else if (acc->component_type == ConstBuf::cgltf_component_type_r_8u)
								raw_index = *(uint8_t*)((char*)index_ptr + idx * (stride ? stride : sizeof(uint8_t)));

							uint32_t final_index = raw_index + (uint32_t)vertexOffset;
							if (idx % 3 == 0) iArray[indexOffset / 3 + idx / 3].index.x = (float)final_index;
							if (idx % 3 == 1) iArray[indexOffset / 3 + idx / 3].index.y = (float)final_index;
							if (idx % 3 == 2) iArray[indexOffset / 3 + idx / 3].index.z = (float)final_index;
							iArray[indexOffset / 3 + idx / 3].index.w = 0;
						}
						indexOffset += acc->count;
					}
					else if (prim_vertex_count >= 3) {
						for (size_t tri = 0; tri < prim_vertex_count / 3; ++tri) {
							iArray[indexOffset / 3 + tri].index = float4{
								(float)(vertexOffset + tri * 3 + 0),
								(float)(vertexOffset + tri * 3 + 1),
								(float)(vertexOffset + tri * 3 + 2),
								0.0f
							};
						}
						indexOffset += (prim_vertex_count / 3) * 3;
					}

					vertexOffset += prim_vertex_count;
				}
			}

			ConstBuf::cgltf_free(data);

			// Центрирование и масштаб
			if (vertexCount > 0) {
				float xMax = vArray[0].position.x, xMin = vArray[0].position.x;
				float yMax = vArray[0].position.y, yMin = vArray[0].position.y;
				float zMax = vArray[0].position.z, zMin = vArray[0].position.z;

				for (int i = 1; i < (int)vertexCount; ++i) {
					xMax = max(xMax, vArray[i].position.x); xMin = min(xMin, vArray[i].position.x);
					yMax = max(yMax, vArray[i].position.y); yMin = min(yMin, vArray[i].position.y);
					zMax = max(zMax, vArray[i].position.z); zMin = min(zMin, vArray[i].position.z);
				}

				float xCenter = (xMax + xMin) / 2.0f;
				float yCenter = (yMax + yMin) / 2.0f;
				float zCenter = (zMax + zMin) / 2.0f;
				float xSize = xMax - xMin, ySize = yMax - yMin, zSize = zMax - zMin;
				float maxSize = max(max(xSize, ySize), zSize);
				float scale = maxSize > 0.00001f ? (4.0f / maxSize) : 1.0f;
				modelCenterScale = float4(xCenter, yCenter, zCenter, scale);
			}

			CreateSB(0, sizeof(ConstBuf::vertex), vertexCount, vArray);
			CreateSB(1, sizeof(ConstBuf::index), triangleCount, iArray);

			loaded = true;
			Log("GLTF asset " + filename + " loaded successfully\n");
			return true;
		}
	};

	// ============================================================
	// PER-INSTANCE: Instance — своя поза, свои playStates, свой boneBuffer
	// ============================================================
	struct MeshInstance {
		MeshAsset* asset = nullptr;

		// Runtime-состояние анимаций (индекс соответствует asset->clips)
		struct ClipPlayState {
			float currentTime = 0.0f;
			float duration = 0.0f;
			float realWeight = 0.0f;
			float weight = 1.0f;
			float speed = 1.0f;
			bool  isPlaying = false;
			bool  looped = false;
		};
		::std::vector<ClipPlayState> playStates;

		// Текущая поза (копия bind pose, мутируется анимацией)
		::std::vector<ConstBuf::gltfAnim::Joint> joints;

		XMMATRIX bonePalette[BoneLimit];
		ID3D11Buffer* boneBuffer = nullptr;

		XMMATRIX model = XMMatrixIdentity();
		float4 color = float4(1, 1, 1, 1);
		bool randomSurfaceSampling = false;

		float lookYawTarget = 0.0f, lookYawCurrent = 0.0f;
		float lookPitchTarget = 0.0f, lookPitchCurrent = 0.0f;
		bool lookAtEnabled = true;

		// ---------- Привязка к asset ----------
		void Attach(MeshAsset* a)
		{
			asset = a;
			if (!asset) return;

			joints = asset->bindJoints;                       // копия bind pose
			playStates.assign(asset->clips.size(), {});       // свои состояния
			for (size_t i = 0; i < asset->clips.size(); i++) {
				MeshAsset::ClipData& clip = asset->clips[i];
				playStates[i].duration = clip.duration;
			}

			CreateBoneBuffer(device);

			Log("Asset attached to instance successfully. Amount of animations: " + std::to_string(asset->clips.size()) + "\n");
		}

		void CreateBoneBuffer(ID3D11Device* device)
		{
			if (boneBuffer) return;
			D3D11_BUFFER_DESC desc{};
			desc.Usage = D3D11_USAGE_DEFAULT;
			desc.ByteWidth = sizeof(bonePalette);
			desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			desc.CPUAccessFlags = 0;
			desc.StructureByteStride = 16;
			device->CreateBuffer(&desc, nullptr, &boneBuffer);
		}

		// ---------- Geometry bind (через asset) ----------
		void LoadToShaders() const {
			if (asset) asset->LoadToShaders();
		}

		void BindBones(ID3D11DeviceContext* ctx)
		{
			if (!boneBuffer) return;
			ctx->UpdateSubresource(boneBuffer, 0, nullptr, bonePalette, 0, 0);
			ctx->VSSetConstantBuffers(4, 1, &boneBuffer);
		}

		// ---------- Pose helpers ----------
		inline void ResolveGlobalPoseJoint(size_t idx, ::std::vector<char>& resolved, ::std::vector<char>& inStack)
		{
			if (idx >= joints.size() || resolved[idx]) return;
			if (inStack[idx]) { joints[idx].global = joints[idx].local; resolved[idx] = 1; return; }

			inStack[idx] = 1;
			const int p = joints[idx].parent;
			if (p < 0 || (size_t)p >= joints.size()) joints[idx].global = joints[idx].local;
			else {
				ResolveGlobalPoseJoint((size_t)p, resolved, inStack);
				const XMMATRIX parent = XMLoadFloat4x4(&joints[p].global);
				const XMMATRIX local = XMLoadFloat4x4(&joints[idx].local);
				XMStoreFloat4x4(&joints[idx].global, local * parent);
			}
			inStack[idx] = 0;
			resolved[idx] = 1;
		}

		inline void UpdateGlobalPose()
		{
			if (joints.empty()) return;
			::std::vector<char> resolved(joints.size(), 0);
			::std::vector<char> inStack(joints.size(), 0);
			for (size_t i = 0; i < joints.size(); ++i) ResolveGlobalPoseJoint(i, resolved, inStack);
		}

		inline void BuildBonePalette()
		{
			for (int i = 0; i < BoneLimit; ++i) bonePalette[i] = XMMatrixIdentity();
			const size_t count = ::std::min<size_t>(joints.size(), BoneLimit);
			for (size_t i = 0; i < count; ++i) {
				const XMMATRIX global = XMLoadFloat4x4(&joints[i].global);
				const XMMATRIX inverseBind = XMLoadFloat4x4(&joints[i].inverseBind);
				bonePalette[i] = XMMatrixTranspose(inverseBind * global);
			}
		}

		inline void ResetToBindPose()
		{
			if (!asset) return;
			for (size_t i = 0; i < joints.size() && i < asset->bindLocal.size(); ++i)
				joints[i].local = asset->bindLocal[i];
			UpdateGlobalPose();
		}

		// ---------- LookAt (как было) ----------
		inline void SetLookAtYaw(float yaw)
		{
			ConstBuf::gltfAnim::lookAtConfig.Resolve(joints);

			lookYawTarget =
				std::clamp(
					yaw,
					-ConstBuf::gltfAnim::lookAtConfig.maxYaw,
					ConstBuf::gltfAnim::lookAtConfig.maxYaw);
		}

		inline void SetLookAtPitch(float pitch)
		{
			ConstBuf::gltfAnim::lookAtConfig.Resolve(joints);

			lookPitchTarget =
				std::clamp(
					pitch,
					-ConstBuf::gltfAnim::lookAtConfig.maxPitch,
					ConstBuf::gltfAnim::lookAtConfig.maxPitch);
		}

		inline void SetLookAtEnabled(bool enabled)
		{
			lookAtEnabled = enabled;
		}

		inline void ResetLookAtPose()
		{
			lookYawTarget = 0.0f;
			lookYawCurrent = 0.0f;

			lookPitchTarget = 0.0f;
			lookPitchCurrent = 0.0f;
		}

		inline void ApplyLookAtRotation(float deltaTime)
		{
			if (!lookAtEnabled || joints.empty()) return;
			ConstBuf::gltfAnim::lookAtConfig.Resolve(joints);
			if (ConstBuf::gltfAnim::lookAtConfig.headIdx < 0 ||
				ConstBuf::gltfAnim::lookAtConfig.headIdx >= (int)joints.size()) return;

			lookYawTarget = std::clamp(lookYawTarget,
				-ConstBuf::gltfAnim::lookAtConfig.maxYaw, ConstBuf::gltfAnim::lookAtConfig.maxYaw);
			lookPitchTarget = std::clamp(lookPitchTarget,
				-ConstBuf::gltfAnim::lookAtConfig.maxPitch, ConstBuf::gltfAnim::lookAtConfig.maxPitch);
			lookYawCurrent = lookYawTarget;
			lookPitchCurrent = lookPitchTarget;

			::std::vector<int> chain;
			int jointIdx = ConstBuf::gltfAnim::lookAtConfig.headIdx;
			while (jointIdx >= 0 && jointIdx < (int)joints.size()) {
				chain.push_back(jointIdx);
				if (jointIdx == ConstBuf::gltfAnim::lookAtConfig.hipsIdx) break;
				jointIdx = joints[jointIdx].parent;
			}
			if (chain.empty()) return;

			const float lastIndex = (float)(chain.size() - 1);
			const float bodyFollowPower = 0.55f;

			for (int ci = (int)chain.size() - 1; ci >= 0; --ci) {
				jointIdx = chain[ci];
				const float linearPosition = lastIndex > 0.0f ? 1.0f - (float)ci / lastIndex : 1.0f;
				const float position = powf(linearPosition, bodyFollowPower);
				const float parentLinearPosition = ci + 1 < (int)chain.size()
					? 1.0f - (float)(ci + 1) / lastIndex : 0.0f;
				const float parentPosition = powf(parentLinearPosition, bodyFollowPower);
				const float segmentWeight = position - parentPosition;

				XMMATRIX local = XMLoadFloat4x4(&joints[jointIdx].local);
				XMVECTOR s, r, t;
				if (!XMMatrixDecompose(&s, &r, &t, local)) continue;

				const float yaw = -lookYawTarget * segmentWeight;
				const float pitch = lookPitchTarget * segmentWeight;
				XMVECTOR qYaw = XMQuaternionRotationAxis(XMVectorSet(0, 1, 0, 0), yaw);
				XMVECTOR qPitch = XMQuaternionRotationAxis(XMVectorSet(1, 0, 0, 0), pitch);
				XMVECTOR delta = XMQuaternionNormalize(XMQuaternionMultiply(qYaw, qPitch));
				XMVECTOR newR = XMQuaternionNormalize(XMQuaternionMultiply(r, delta));

				XMMATRIX newLocal = XMMatrixScalingFromVector(s) *
					XMMatrixRotationQuaternion(newR) *
					XMMatrixTranslationFromVector(t);
				XMStoreFloat4x4(&joints[jointIdx].local, newLocal);
			}
		}

		inline bool IsLookAtUpperBodyJoint(int jointIndex) const
		{
			ConstBuf::gltfAnim::lookAtConfig.Resolve(joints);
			int current = ConstBuf::gltfAnim::lookAtConfig.headIdx;
			while (current >= 0 && current < (int)joints.size()) {
				if (current == jointIndex) return true;
				current = joints[current].parent;
			}
			return false;
		}

		// ---------- Play / Stop (per-instance) ----------
		inline void PlayAnimation(int id, float time = DefaultBlendTime) {
			if (!asset || id < 0 || id >= (int)playStates.size()) return;
			auto& st = playStates[id];
			if (st.isPlaying) return;

			st.currentTime = 0.0f;
			st.isPlaying = true;
			st.realWeight = 0.0f;
			ConstBuf::interp::Animate(st.realWeight, 1.0f, time);
		}

		inline void StopAnimation(int id, float time = DefaultBlendTime) {
			if (!asset || id < 0 || id >= (int)playStates.size()) return;
			auto& st = playStates[id];
			if (!st.isPlaying) return;
			st.isPlaying = false;
			ConstBuf::interp::Animate(st.realWeight, 0.0f, time);
		}

		// Прямой доступ к состоянию клипа — совместимо со старым кодом
		ClipPlayState& Animation(int id) { return playStates[id]; }
		const ClipPlayState& Animation(int id) const { return playStates[id]; }

		// ---------- Update (per-instance) ----------
		inline void Update(float deltaTime)
		{
			if (!asset) return;

			ResetToBindPose();

			if (asset->clips.empty() || joints.empty()) {
				BuildBonePalette();
				return;
			}

			bool anyPlaying = false;
			for (size_t i = 0; i < playStates.size(); ++i) {
				const auto& st = playStates[i];
				if ((st.isPlaying || st.realWeight > 0.0f) && st.weight > 0.0f && asset->clips[i].duration > 0.0f)
					anyPlaying = true;
			}
			if (!anyPlaying) { BuildBonePalette(); return; }

			::std::vector<XMVECTOR> accumScale(joints.size(), XMVectorSet(1, 1, 1, 1));
			::std::vector<XMVECTOR> accumRotation(joints.size(), XMQuaternionIdentity());
			::std::vector<XMVECTOR> accumTranslation(joints.size(), XMVectorZero());
			::std::vector<bool> jointAnimated(joints.size(), false);
			::std::vector<float> jointWeightSum(joints.size(), 0.0f);

			struct OverridePose {
				float priority = 0.0f, blend = 0.0f;
				::std::vector<XMVECTOR> scale, rotation, translation;
				::std::vector<bool> animated;
			};
			::std::vector<OverridePose> overridePoses;

			for (size_t i = 0; i < asset->clips.size(); ++i)
			{
				const auto& clipData = asset->clips[i];
				auto& st = playStates[i];

				if ((!st.isPlaying && st.realWeight <= 0.0f) || st.weight <= 0.0f || clipData.duration <= 0.0f)
					continue;

				if (st.looped)
					st.currentTime = fmodf(st.currentTime + deltaTime * st.speed, clipData.duration);
				else {
					st.currentTime += deltaTime * st.speed;
					if (st.currentTime > clipData.duration || st.currentTime < 0.0f) {
						st.currentTime = clamp(st.currentTime, 0.0f, clipData.duration);
						StopAnimation((int)i);
					}
				}

				const float realWeight = clamp(st.realWeight, 0.0f, 1.0f);
				const bool isOverride = st.weight > 1.0f;
				const float effectiveWeight = st.weight * realWeight;
				if (realWeight <= 0.0f) continue;

				OverridePose* overridePose = nullptr;
				if (isOverride) {
					overridePoses.emplace_back();
					overridePose = &overridePoses.back();
					overridePose->priority = st.weight;
					overridePose->blend = realWeight;
					overridePose->scale.assign(joints.size(), XMVectorSet(1, 1, 1, 1));
					overridePose->rotation.assign(joints.size(), XMQuaternionIdentity());
					overridePose->translation.assign(joints.size(), XMVectorZero());
					overridePose->animated.assign(joints.size(), false);
				}

				for (size_t jointIdx = 0; jointIdx < joints.size(); ++jointIdx) {
					if (i == 7 && IsLookAtUpperBodyJoint((int)jointIdx)) continue;

					XMVECTOR scale = XMVectorSet(1, 1, 1, 1);
					XMVECTOR rotation = XMQuaternionIdentity();
					XMVECTOR translation = XMVectorZero();
					XMVECTOR ds, dr, dt;
					const XMMATRIX currentLocal = XMLoadFloat4x4(&joints[jointIdx].local);
					if (XMMatrixDecompose(&ds, &dr, &dt, currentLocal)) {
						scale = ds; rotation = dr; translation = dt;
					}

					bool animated = false;
					for (const auto& channel : clipData.channels) {
						if (channel.joint != (int)jointIdx || channel.times.empty() || channel.values.empty()) continue;
						animated = true;

						size_t key = 0;
						for (size_t k = 0; k + 1 < channel.times.size(); ++k) {
							key = k;
							if (st.currentTime < channel.times[k + 1]) break;
						}

						float alpha = 0.0f;
						XMVECTOR a = XMLoadFloat4(&channel.values[key]);
						XMVECTOR b = a;
						if (key + 1 < channel.times.size()) {
							const float t0 = channel.times[key], t1 = channel.times[key + 1];
							if (t1 - t0 > 0.0001f) {
								alpha = std::clamp((st.currentTime - t0) / (t1 - t0), 0.0f, 1.0f);
								b = XMLoadFloat4(&channel.values[key + 1]);
							}
						}

						if (channel.path == ConstBuf::cgltf_animation_path_type_translation)
							translation = XMVectorLerp(a, b, alpha);
						else if (channel.path == ConstBuf::cgltf_animation_path_type_rotation) {
							a = XMQuaternionNormalize(a);
							b = XMQuaternionNormalize(b);
							if (XMVectorGetX(XMQuaternionDot(a, b)) < 0.0f) b = XMVectorNegate(b);
							rotation = XMQuaternionNormalize(XMQuaternionSlerp(a, b, alpha));
						}
						else if (channel.path == ConstBuf::cgltf_animation_path_type_scale) {
							scale = XMVectorLerp(a, b, alpha);
						}
					}

					if (animated) {
						if (isOverride) {
							overridePose->scale[jointIdx] = scale;
							overridePose->rotation[jointIdx] = rotation;
							overridePose->translation[jointIdx] = translation;
							overridePose->animated[jointIdx] = true;
							continue;
						}
						if (!jointAnimated[jointIdx]) {
							accumScale[jointIdx] = scale;
							accumRotation[jointIdx] = rotation;
							accumTranslation[jointIdx] = translation;
							jointAnimated[jointIdx] = true;
							jointWeightSum[jointIdx] = effectiveWeight;
						}
						else {
							float blend = effectiveWeight / (jointWeightSum[jointIdx] + effectiveWeight);
							accumScale[jointIdx] = XMVectorLerp(accumScale[jointIdx], scale, blend);
							accumTranslation[jointIdx] = XMVectorLerp(accumTranslation[jointIdx], translation, blend);
							accumRotation[jointIdx] = XMQuaternionSlerp(accumRotation[jointIdx], rotation, blend);
							jointWeightSum[jointIdx] += effectiveWeight;
						}
					}
				}
			}

			std::stable_sort(overridePoses.begin(), overridePoses.end(),
				[](const OverridePose& a, const OverridePose& b) { return a.priority < b.priority; });

			for (const auto& pose : overridePoses)
				for (size_t jointIdx = 0; jointIdx < joints.size(); ++jointIdx) {
					if (!pose.animated[jointIdx]) continue;
					if (!jointAnimated[jointIdx]) {
						XMVECTOR cs = XMVectorSet(1, 1, 1, 1), cr = XMQuaternionIdentity(), ct = XMVectorZero();
						if (!XMMatrixDecompose(&cs, &cr, &ct, XMLoadFloat4x4(&joints[jointIdx].local))) {
							cs = XMVectorSet(1, 1, 1, 1); cr = XMQuaternionIdentity(); ct = XMVectorZero();
						}
						accumScale[jointIdx] = cs; accumRotation[jointIdx] = cr;
						accumTranslation[jointIdx] = ct; jointAnimated[jointIdx] = true;
					}
					accumScale[jointIdx] = XMVectorLerp(accumScale[jointIdx], pose.scale[jointIdx], pose.blend);
					accumRotation[jointIdx] = XMQuaternionSlerp(accumRotation[jointIdx], pose.rotation[jointIdx], pose.blend);
					accumTranslation[jointIdx] = XMVectorLerp(accumTranslation[jointIdx], pose.translation[jointIdx], pose.blend);
				}

			for (size_t jointIdx = 0; jointIdx < joints.size(); ++jointIdx) {
				if (!jointAnimated[jointIdx]) continue;
				const XMMATRIX local = XMMatrixScalingFromVector(accumScale[jointIdx]) *
					XMMatrixRotationQuaternion(accumRotation[jointIdx]) *
					XMMatrixTranslationFromVector(accumTranslation[jointIdx]);
				XMStoreFloat4x4(&joints[jointIdx].local, local);
			}

			ApplyLookAtRotation(deltaTime);
			UpdateGlobalPose();
			BuildBonePalette();
		}
	};

	//struct mesh {
	//	bool loaded = false;

	//	::std::vector<ConstBuf::gltfAnim::Joint> joints;
	//	::std::vector<ConstBuf::gltfAnim::AnimationClip> animations;
	//	::std::vector<XMFLOAT4X4> bindLocal;
	//	//::std::string modelPath;
	//	//::std::string animationPath;
	//	float4 modelCenterScale = float4(0, 0, 0, 0);
	//	XMMATRIX bonePalette[BoneLimit];

	//	// LookAt state. Values are supplied by inputController.
	//	float lookYawTarget = 0.0f;
	//	float lookYawCurrent = 0.0f;
	//	float lookPitchTarget = 0.0f;
	//	float lookPitchCurrent = 0.0f;
	//	bool lookAtEnabled = true;

	//	XMMATRIX model = XMMatrixIdentity();
	//	float4 color = float4(1, 1, 1, 1);
	//	bool randomSurfaceSampling = false;

	//	ConstBuf::vertex* vArray = nullptr;
	//	ConstBuf::index* iArray = nullptr;

	//	uint32_t vertexCount = 0;
	//	uint32_t triangleCount = 0;

	//	ID3D11Buffer* pSBuffer[2] = { nullptr, nullptr };
	//	ID3D11ShaderResourceView* pSB_SRV[2] = { nullptr, nullptr };

	//	ID3D11Buffer* boneBuffer = nullptr;

	//	void CreateSB(int slot, int size, int count, auto& data)
	//	{

	//		if (pSBuffer[slot]) { pSBuffer[slot]->Release(); pSBuffer[slot] = nullptr; }
	//		if (pSB_SRV[slot]) { pSB_SRV[slot]->Release(); pSB_SRV[slot] = nullptr; }


	//		D3D11_SUBRESOURCE_DATA initData = {};
	//		initData.pSysMem = data;

	//		D3D11_BUFFER_DESC bufferDesc = {};
	//		bufferDesc.ByteWidth = size * count;
	//		bufferDesc.Usage = D3D11_USAGE_IMMUTABLE;
	//		bufferDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE; // Для чтения в шейдере
	//		bufferDesc.CPUAccessFlags = 0;
	//		bufferDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
	//		bufferDesc.StructureByteStride = size; // Обязательно для Structured Buffer

	//		HRESULT hr = device->CreateBuffer(&bufferDesc, &initData, &pSBuffer[slot]);

	//		// 2. Создаем Shader Resource View (SRV)
	//		D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
	//		srvDesc.Format = DXGI_FORMAT_UNKNOWN; // Всегда UNKNOWN для Structured Buffer
	//		srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
	//		srvDesc.Buffer.FirstElement = 0;
	//		srvDesc.Buffer.NumElements = count;

	//		HRESULT hr2 = device->CreateShaderResourceView(pSBuffer[slot], &srvDesc, &pSB_SRV[slot]);
	//	}

	//	void BindSB(int slot)
	//	{
	//		context->VSSetShaderResources(slot, 1, &pSB_SRV[slot]);
	//	}

	//	inline int NodeIndex(ConstBuf::cgltf_data* data, const ConstBuf::cgltf_node* node)
	//	{
	//		if (!node)
	//		{
	//			return -1;
	//		}
	//		return static_cast<int>(node - data->nodes);
	//	}

	//	inline int FindJointByName(const char* name)
	//	{
	//		if (!name || !name[0])
	//		{
	//			return -1;
	//		}

	//		for (size_t i = 0; i < joints.size(); ++i)
	//		{
	//			if (joints[i].name == name)
	//			{
	//				return static_cast<int>(i);
	//			}
	//		}

	//		return -1;
	//	}

	//	inline ::std::string BaseName(const char* path)
	//	{
	//		if (!path || !path[0])
	//		{
	//			return "";
	//		}

	//		::std::string value(path);
	//		const size_t slash = value.find_last_of("\\/");
	//		if (slash != ::std::string::npos)
	//		{
	//			value = value.substr(slash + 1);
	//		}
	//		return value;
	//	}

	//	inline ::std::string CanonicalizeJointName(const ::std::string& name)
	//	{
	//		if (name.size() > 4)
	//		{
	//			const size_t dot = name.size() - 4;
	//			if (name[dot] == '.' &&
	//				name[dot + 1] >= '0' && name[dot + 1] <= '9' &&
	//				name[dot + 2] >= '0' && name[dot + 2] <= '9' &&
	//				name[dot + 3] >= '0' && name[dot + 3] <= '9')
	//			{
	//				return name.substr(0, dot);
	//			}
	//		}
	//		return name;
	//	}

	//	inline int ResolveAnimationTargetJoint(ConstBuf::cgltf_data* data, ConstBuf::cgltf_node* node, bool remapToCurrentSkeleton)
	//	{
	//		if (!remapToCurrentSkeleton)
	//		{
	//			return NodeIndex(data, node);
	//		}

	//		const int byName = FindJointByName(node ? node->name : nullptr);
	//		if (byName >= 0)
	//		{
	//			return byName;
	//		}

	//		if (node && node->name)
	//		{
	//			const ::std::string canonical = CanonicalizeJointName(node->name);
	//			for (size_t i = 0; i < joints.size(); ++i)
	//			{
	//				if (CanonicalizeJointName(joints[i].name) == canonical)
	//				{
	//					return static_cast<int>(i);
	//				}
	//			}
	//		}

	//		const int byIndex = NodeIndex(data, node);
	//		if (byIndex >= 0 && byIndex < static_cast<int>(joints.size()))
	//		{
	//			return byIndex;
	//		}

	//		return -1;
	//	}

	//	inline void ResolveGlobalPoseJoint(size_t idx, ::std::vector<char>& resolved, ::std::vector<char>& inStack)
	//	{
	//		if (idx >= joints.size() || resolved[idx])
	//		{
	//			return;
	//		}

	//		if (inStack[idx])
	//		{
	//			joints[idx].global = joints[idx].local;
	//			resolved[idx] = 1;
	//			return;
	//		}

	//		inStack[idx] = 1;

	//		const int parentIdx = joints[idx].parent;
	//		if (parentIdx < 0 || static_cast<size_t>(parentIdx) >= joints.size())
	//		{
	//			joints[idx].global = joints[idx].local;
	//		}
	//		else
	//		{
	//			ResolveGlobalPoseJoint(static_cast<size_t>(parentIdx), resolved, inStack);

	//			const XMMATRIX parent = XMLoadFloat4x4(&joints[parentIdx].global);
	//			const XMMATRIX local = XMLoadFloat4x4(&joints[idx].local);
	//			XMStoreFloat4x4(&joints[idx].global, local * parent);
	//		}

	//		inStack[idx] = 0;
	//		resolved[idx] = 1;
	//	}

	//	inline XMMATRIX ReadNodeLocal(const ConstBuf::cgltf_node& node)
	//	{
	//		if (node.has_matrix)
	//		{
	//			XMFLOAT4X4 m{};
	//			for (int r = 0; r < 4; ++r)
	//			{
	//				for (int c = 0; c < 4; ++c)
	//				{
	//					m.m[r][c] = node.matrix[r * 4 + c];
	//				}
	//			}
	//			return XMLoadFloat4x4(&m);
	//		}

	//		XMVECTOR translation = XMVectorZero();
	//		if (node.has_translation)
	//		{
	//			translation = XMVectorSet(node.translation[0], node.translation[1], node.translation[2], 0.0f);
	//		}

	//		XMVECTOR rotation = XMQuaternionIdentity();
	//		if (node.has_rotation)
	//		{
	//			rotation = XMQuaternionNormalize(
	//				XMVectorSet(node.rotation[0], node.rotation[1], node.rotation[2], node.rotation[3]));
	//		}

	//		XMVECTOR scale = XMVectorSet(1.0f, 1.0f, 1.0f, 1.0f);
	//		if (node.has_scale)
	//		{
	//			scale = XMVectorSet(node.scale[0], node.scale[1], node.scale[2], 1.0f);
	//		}

	//		return XMMatrixScalingFromVector(scale) *
	//			XMMatrixRotationQuaternion(rotation) *
	//			XMMatrixTranslationFromVector(translation);
	//	}

	//	inline void FillSkinDefaults(ConstBuf::vertex& out)
	//	{
	//		out.joints = XMUINT4(0, 0, 0, 0);
	//		out.weights = XMFLOAT4(1.0f, 0.0f, 0.0f, 0.0f);
	//	}

	//	inline void UpdateGlobalPose()
	//	{
	//		if (joints.empty())
	//		{
	//			return;
	//		}

	//		::std::vector<char> resolved(joints.size(), 0);
	//		::std::vector<char> inStack(joints.size(), 0);

	//		for (size_t i = 0; i < joints.size(); ++i)
	//		{
	//			ResolveGlobalPoseJoint(i, resolved, inStack);
	//		}
	//	}

	//	inline void BuildBonePalette()
	//	{
	//		for (int i = 0; i < BoneLimit; ++i)
	//		{
	//			bonePalette[i] = XMMatrixIdentity();
	//		}

	//		const size_t count = ::std::min<size_t>(joints.size(), BoneLimit);
	//		for (size_t i = 0; i < count; ++i)
	//		{
	//			const XMMATRIX global = XMLoadFloat4x4(&joints[i].global);
	//			const XMMATRIX inverseBind = XMLoadFloat4x4(&joints[i].inverseBind);
	//			bonePalette[i] = XMMatrixTranspose(inverseBind * global);
	//		}
	//	}

	//	inline void ResetToBindPose()
	//	{
	//		for (size_t i = 0; i < joints.size() && i < bindLocal.size(); ++i)
	//		{
	//			joints[i].local = bindLocal[i];
	//		}
	//		UpdateGlobalPose();
	//	}

	//	inline bool ReadAnimations(ConstBuf::cgltf_data* data, bool replaceExisting = true, bool remapToCurrentSkeleton = false)
	//	{
	//		if (replaceExisting)
	//		{
	//			animations.clear();
	//		}

	//		const size_t oldCount = animations.size();

	//		for (ConstBuf::cgltf_size ai = 0; ai < data->animations_count; ++ai)
	//		{
	//			ConstBuf::cgltf_animation& src = data->animations[ai];
	//			ConstBuf::gltfAnim::AnimationClip clip;
	//			clip.name = src.name ? src.name : "";

	//			for (ConstBuf::cgltf_size ci = 0; ci < src.channels_count; ++ci)
	//			{
	//				ConstBuf::cgltf_animation_channel& srcChannel = src.channels[ci];
	//				if (!srcChannel.sampler || !srcChannel.target_node)
	//				{
	//					continue;
	//				}

	//				ConstBuf::cgltf_animation_sampler& sampler = *srcChannel.sampler;
	//				if (!sampler.input || !sampler.output)
	//				{
	//					continue;
	//				}

	//				ConstBuf::gltfAnim::AnimationChannel channel;
	//				if (remapToCurrentSkeleton)
	//				{
	//					channel.joint = ResolveAnimationTargetJoint(data, srcChannel.target_node, true);
	//				}
	//				else
	//				{
	//					channel.joint = ResolveAnimationTargetJoint(data, srcChannel.target_node, false);
	//				}
	//				if (channel.joint < 0)
	//				{
	//					continue;
	//				}
	//				channel.path = srcChannel.target_path;
	//				channel.times.resize(sampler.input->count);

	//				for (ConstBuf::cgltf_size i = 0; i < sampler.input->count; ++i)
	//				{
	//					float value = 0.0f;
	//					ConstBuf::cgltf_accessor_read_float(sampler.input, i, &value, 1);
	//					channel.times[i] = value;
	//					clip.duration = (::std::max)(clip.duration, value);
	//				}

	//				const bool isRotation = channel.path == ConstBuf::cgltf_animation_path_type_rotation;
	//				const bool isCubicSpline = sampler.interpolation == ConstBuf::cgltf_interpolation_type_cubic_spline;
	//				channel.values.resize(channel.times.size());
	//				for (size_t i = 0; i < channel.times.size(); ++i)
	//				{
	//					ConstBuf::cgltf_size sampleIndex = isCubicSpline ? static_cast<ConstBuf::cgltf_size>(i * 3 + 1) : static_cast<ConstBuf::cgltf_size>(i);
	//					if (sampleIndex >= sampler.output->count) sampleIndex = sampler.output->count - 1;

	//					float values[4]{ 0.0f, 0.0f, 0.0f, isRotation ? 1.0f : 0.0f };
	//					ConstBuf::cgltf_accessor_read_float(sampler.output, sampleIndex, values, isRotation ? 4 : 3);
	//					channel.values[i] = XMFLOAT4(values[0], values[1], values[2], values[3]);
	//				}

	//				clip.channels.push_back(::std::move(channel));
	//			}

	//			if (!clip.channels.empty())
	//			{
	//				animations.push_back(::std::move(clip));
	//			}
	//		}

	//		const bool added = animations.size() > oldCount;
	//		if (added)
	//		{
	//			int animId = static_cast<int>(oldCount);

	//			ConstBuf::gltfAnim::AnimationClip& clip = animations[animId];
	//			clip.currentTime = 0.0f;
	//			ResetToBindPose();
	//			BuildBonePalette();
	//		}
	//		return added;
	//	}

	//	inline bool LoadAnimationFile(const char* path, bool remapToCurrentSkeleton = true)
	//	{
	//		ConstBuf::cgltf_options opts{};
	//		ConstBuf::cgltf_data* data = nullptr;

	//		if (ConstBuf::cgltf_parse_file(&opts, path, &data) != ConstBuf::cgltf_result_success) {
	//			Log("Failed to parse file path: ");
	//			Log(path);
	//			Log("\n");
	//			return false;
	//		}

	//		if (ConstBuf::cgltf_load_buffers(&opts, data, path) != ConstBuf::cgltf_result_success)
	//		{
	//			Log("Failed to load buffers: ");
	//			Log(path);
	//			Log("\n");
	//			ConstBuf::cgltf_free(data);
	//			return false;
	//		}

	//		bool added = ReadAnimations(data, false, remapToCurrentSkeleton);
	//		ConstBuf::cgltf_free(data);

	//		Log("Animation ");
	//		Log(path);
	//		Log(" loaded successfully\n");

	//		return added;
	//	}

	//	inline void CreateBoneBuffer(ID3D11Device* device)
	//	{
	//		if (boneBuffer)
	//		{
	//			return;
	//		}

	//		D3D11_BUFFER_DESC desc{};
	//		desc.Usage = D3D11_USAGE_DEFAULT;
	//		desc.ByteWidth = sizeof(bonePalette);
	//		desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	//		desc.CPUAccessFlags = 0;
	//		desc.StructureByteStride = 16;
	//		device->CreateBuffer(&desc, nullptr, &boneBuffer);
	//	}

	//	inline void BindBones(ID3D11DeviceContext* context)
	//	{
	//		if (!boneBuffer)
	//		{
	//			return;
	//		}

	//		context->UpdateSubresource(boneBuffer, 0, nullptr, bonePalette, 0, 0);
	//		context->VSSetConstantBuffers(4, 1, &boneBuffer);
	//	}

	//	inline void ReadSkeleton(ConstBuf::cgltf_data* data)
	//	{
	//		joints.clear();
	//		bindLocal.clear();

	//		joints.resize(data->nodes_count);
	//		bindLocal.resize(data->nodes_count);

	//		for (ConstBuf::cgltf_size i = 0; i < data->nodes_count; ++i)
	//		{
	//			ConstBuf::cgltf_node& node = data->nodes[i];
	//			ConstBuf::gltfAnim::Joint& joint = joints[i];
	//			joint.name = node.name ? node.name : "";
	//			joint.parent = -1;
	//			XMMATRIX local = ReadNodeLocal(node);
	//			XMStoreFloat4x4(&joint.local, local);
	//			XMStoreFloat4x4(&joint.global, local);
	//			XMStoreFloat4x4(&joint.inverseBind, XMMatrixIdentity());
	//			bindLocal[i] = joint.local;
	//		}

	//		for (ConstBuf::cgltf_size i = 0; i < data->nodes_count; ++i)
	//		{
	//			ConstBuf::cgltf_node& node = data->nodes[i];
	//			for (ConstBuf::cgltf_size c = 0; c < node.children_count; ++c)
	//			{
	//				const int child = NodeIndex(data, node.children[c]);
	//				if (child >= 0 && child < static_cast<int>(joints.size()))
	//				{
	//					joints[child].parent = static_cast<int>(i);
	//				}
	//			}
	//		}

	//		UpdateGlobalPose();

	//		for (size_t i = 0; i < joints.size(); ++i)
	//		{
	//			const XMMATRIX global = XMLoadFloat4x4(&joints[i].global);
	//			XMStoreFloat4x4(&joints[i].inverseBind, XMMatrixInverse(nullptr, global));
	//		}

	//		if (data->skins_count > 0)
	//		{
	//			ConstBuf::cgltf_skin& skin = data->skins[0];
	//			if (skin.inverse_bind_matrices)
	//			{
	//				for (ConstBuf::cgltf_size i = 0; i < skin.joints_count; ++i)
	//				{
	//					const int nodeIndex = NodeIndex(data, skin.joints[i]);
	//					if (nodeIndex < 0 || nodeIndex >= static_cast<int>(joints.size()))
	//					{
	//						continue;
	//					}

	//					float values[16]{};
	//					if (cgltf_accessor_read_float(skin.inverse_bind_matrices, i, values, 16))
	//					{
	//						XMFLOAT4X4 ib{};
	//						for (int r = 0; r < 4; ++r)
	//						{
	//							for (int c = 0; c < 4; ++c)
	//							{
	//								ib.m[r][c] = values[r * 4 + c];
	//							}
	//						}
	//						joints[nodeIndex].inverseBind = ib;
	//					}
	//				}
	//			}
	//		}

	//		BuildBonePalette();
	//	}

	//	bool LoadObjToPointersGLTF(const ::std::string& filename, ConstBuf::vertex** outVertices, ConstBuf::index** outIndices)
	//	{
	//		ConstBuf::cgltf_options options = {};
	//		ConstBuf::cgltf_data* data = NULL;
	//		ConstBuf::cgltf_result result = cgltf_parse_file(&options, filename.c_str(), &data);

	//		if (result == ConstBuf::cgltf_result_success)
	//		{

	//			result = cgltf_load_buffers(&options, data, filename.c_str());
	//			if (result != ConstBuf::cgltf_result_success) {
	//				return false;
	//			}

	//			ReadSkeleton(data);
	//			ReadAnimations(data);

	//			vertexCount = 0;
	//			triangleCount = 0;

	//			for (size_t i = 0; i < data->meshes_count; ++i) {
	//				ConstBuf::cgltf_mesh* mesh = &data->meshes[i];

	//				for (size_t j = 0; j < mesh->primitives_count; ++j) {
	//					ConstBuf::cgltf_primitive* prim = &mesh->primitives[j];

	//					// Ищем атрибут позиции для подсчета вершин
	//					for (size_t k = 0; k < prim->attributes_count; ++k) {
	//						if (prim->attributes[k].type == ConstBuf::cgltf_attribute_type_position) {
	//							vertexCount += prim->attributes[k].data->count;
	//							break;
	//						}
	//					}
	//					// Считаем индексы
	//					if (prim->indices) {
	//						triangleCount += (uint32_t)(prim->indices->count / 3);
	//					}
	//					else {
	//						for (size_t k = 0; k < prim->attributes_count; ++k) {
	//							if (prim->attributes[k].type == ConstBuf::cgltf_attribute_type_position) {
	//								triangleCount += (uint32_t)(prim->attributes[k].data->count / 3);
	//								break;
	//							}
	//						}
	//					}
	//				}
	//			}


	//			// 2. Выделение памяти по вашему шаблону
	//			if (*outVertices) {
	//				delete[] * outVertices;
	//				*outVertices = nullptr;
	//			}
	//			if (*outIndices) {
	//				delete[] * outIndices;
	//				*outIndices = nullptr;
	//			}

	//			if (vertexCount == 0) return false;

	//			*outVertices = new ConstBuf::vertex[vertexCount];
	//			if (triangleCount > 0) {
	//				*outIndices = new ConstBuf::index[triangleCount];
	//			}

	//			// 3. Второй проход: заполнение массивов данные

	//			size_t vertexOffset = 0;
	//			size_t indexOffset = 0;

	//			for (size_t i = 0; i < data->meshes_count; ++i)
	//			{
	//				ConstBuf::cgltf_mesh* mesh = &data->meshes[i];

	//				for (size_t j = 0; j < mesh->primitives_count; ++j) {
	//					ConstBuf::cgltf_primitive* prim = &mesh->primitives[j];
	//					size_t prim_vertex_count = 0;



	//					// --- Чтение вершин (Позиции) ---
	//					for (size_t k = 0; k < prim->attributes_count; ++k) {
	//						if (prim->attributes[k].type == ConstBuf::cgltf_attribute_type_position) {
	//							ConstBuf::cgltf_accessor* acc = prim->attributes[k].data;
	//							prim_vertex_count = acc->count;

	//							for (size_t v = 0; v < prim_vertex_count; ++v) {
	//								FillSkinDefaults((*outVertices)[vertexOffset + v]);
	//								float position_element[4] = { 0.0f, 0.0f, 0.0f, 1.0f };

	//								// Безопасная функция cgltf сама учитывает stride, offset, sparse данные и тип компонента
	//								if (cgltf_accessor_read_float(acc, v, position_element, 4)) {
	//									(*outVertices)[vertexOffset + v].position = float4{
	//										position_element[0],
	//										position_element[1],
	//										position_element[2],
	//										(float)i
	//									};
	//								}
	//								else {
	//									// Если не удалось прочитать, пишем нули во избежание мусора
	//									(*outVertices)[vertexOffset + v].position = float4{ 0.0f, 0.0f, 0.0f, 1.0f };
	//								}
	//							}
	//							break;
	//						}
	//					}

	//					// --- Skinning data ---
	//					for (size_t k = 0; k < prim->attributes_count; ++k) {
	//						ConstBuf::cgltf_attribute* attr = &prim->attributes[k];
	//						if (attr->type == ConstBuf::cgltf_attribute_type_joints) {
	//							ConstBuf::cgltf_accessor* acc = attr->data;
	//							for (size_t v = 0; v < acc->count && v < prim_vertex_count; ++v) {
	//								ConstBuf::cgltf_uint joints[4] = { 0, 0, 0, 0 };
	//								if (cgltf_accessor_read_uint(acc, v, joints, 4)) {
	//									XMUINT4 mapped(0, 0, 0, 0);
	//									for (int c = 0; c < 4; ++c) {
	//										uint32_t jointIndex = joints[c];
	//										if (data->skins_count > 0 && jointIndex < data->skins[0].joints_count) {
	//											jointIndex = NodeIndex(data, data->skins[0].joints[jointIndex]);
	//										}
	//										if (c == 0) mapped.x = jointIndex; else if (c == 1) mapped.y = jointIndex; else if (c == 2) mapped.z = jointIndex; else mapped.w = jointIndex;
	//									}
	//									(*outVertices)[vertexOffset + v].joints = mapped;
	//								}
	//							}
	//						}
	//						else if (attr->type == ConstBuf::cgltf_attribute_type_weights) {
	//							ConstBuf::cgltf_accessor* acc = attr->data;
	//							for (size_t v = 0; v < acc->count && v < prim_vertex_count; ++v) {
	//								float weights[4] = { 1.0f, 0.0f, 0.0f, 0.0f };
	//								if (ConstBuf::cgltf_accessor_read_float(acc, v, weights, 4)) {
	//									float sum = weights[0] + weights[1] + weights[2] + weights[3];
	//									if (sum > 0.000001f) {
	//										weights[0] /= sum;
	//										weights[1] /= sum;
	//										weights[2] /= sum;
	//										weights[3] /= sum;
	//									}
	//									(*outVertices)[vertexOffset + v].weights = XMFLOAT4(weights[0], weights[1], weights[2], weights[3]);
	//								}
	//							}
	//						}
	//					}
	//					// --- Чтение индексов ---
	//					if (prim->indices) {
	//						ConstBuf::cgltf_accessor* acc = prim->indices;
	//						char* buffer_base = (char*)acc->buffer_view->buffer->data;
	//						size_t total_offset = acc->buffer_view->offset + acc->offset;
	//						void* index_ptr = (void*)(buffer_base + total_offset);

	//						size_t stride = acc->buffer_view->stride;

	//						for (size_t idx = 0; idx < acc->count; ++idx) {
	//							uint32_t raw_index = 0;

	//							// Определение типа индекса (16-бит или 32-бит)
	//							if (acc->component_type == ConstBuf::cgltf_component_type_r_16u) {
	//								size_t current_stride = stride ? stride : sizeof(uint16_t);
	//								raw_index = *(uint16_t*)((char*)index_ptr + idx * current_stride);
	//							}
	//							else if (acc->component_type == ConstBuf::cgltf_component_type_r_32u) {
	//								size_t current_stride = stride ? stride : sizeof(uint32_t);
	//								raw_index = *(uint32_t*)((char*)index_ptr + idx * current_stride);
	//							}
	//							else if (acc->component_type == ConstBuf::cgltf_component_type_r_8u) {
	//								size_t current_stride = stride ? stride : sizeof(uint8_t);
	//								raw_index = *(uint8_t*)((char*)index_ptr + idx * current_stride);
	//							}

	//							// Смещение индекса с учетом уже добавленных вершин из прошлых примитивов
	//							uint32_t final_index = raw_index + (uint32_t)vertexOffset;

	//							// Запись в вашу структуру float4 (как указано в ТЗ)
	//							if (idx % 3 == 0) (*outIndices)[indexOffset / 3 + idx / 3].index.x = (float)final_index;
	//							if (idx % 3 == 1) (*outIndices)[indexOffset / 3 + idx / 3].index.y = (float)final_index;
	//							if (idx % 3 == 2) (*outIndices)[indexOffset / 3 + idx / 3].index.z = (float)final_index;
	//							(*outIndices)[indexOffset / 3 + idx / 3].index.w = 0;
	//						}
	//						indexOffset += acc->count;
	//					}
	//					else if (prim_vertex_count >= 3) {
	//						for (size_t tri = 0; tri < prim_vertex_count / 3; ++tri) {
	//							(*outIndices)[indexOffset / 3 + tri].index = float4{
	//								(float)(vertexOffset + tri * 3 + 0),
	//								(float)(vertexOffset + tri * 3 + 1),
	//								(float)(vertexOffset + tri * 3 + 2),
	//								0.0f
	//							};
	//						}
	//						indexOffset += (prim_vertex_count / 3) * 3;
	//					}

	//					// Сдвигаем глобальный офсет вершин для следующего примитива
	//					vertexOffset += prim_vertex_count;

	//				}
	//			}



	//			ConstBuf::cgltf_free(data);
	//		}
	//		else {
	//			switch (result) {
	//			case ConstBuf::cgltf_result_file_not_found:
	//				Log("cgltf error: file not found: %s\n", filename.c_str());
	//				break;
	//			case ConstBuf::cgltf_result_io_error:
	//				Log("cgltf error: IO error reading: %s\n", filename.c_str());
	//				break;
	//			case ConstBuf::cgltf_result_invalid_json:
	//				Log("cgltf error: invalid JSON in: %s\n", filename.c_str());
	//				break;
	//			case ConstBuf::cgltf_result_invalid_gltf:
	//				Log("cgltf error: invalid glTF in: %s\n", filename.c_str());
	//				break;
	//			default:
	//				Log("cgltf error: unknown error %d for: %s\n", filename.c_str());
	//				break;
	//			}
	//		}

	//		return result == ConstBuf::cgltf_result_success && vertexCount > 0 && triangleCount > 0;
	//	}

	//	void LoadObj(const char* name)
	//	{
	//		if (loaded) {
	//			Log("Error while loading model ");
	//			Log(name);
	//			Log(". This buffer is already loaded\n");
	//			return;
	//		};

	//		if (LoadObjToPointersGLTF(name, &vArray, &iArray))
	//		{
	//			ConstBuf::gltfAnim::scene.modelPath = name ? name : "";
	//			ConstBuf::gltfAnim::scene.animationPath.clear();
	//			ConstBuf::gltfAnim::scene.status = "Model loaded";
	//			if (vertexCount > 0)
	//			{
	//				float xMax = vArray[0].position.x;
	//				float xMin = vArray[0].position.x;
	//				float yMax = vArray[0].position.y;
	//				float yMin = vArray[0].position.y;
	//				float zMax = vArray[0].position.z;
	//				float zMin = vArray[0].position.z;

	//				for (int i = 1; i < vertexCount; i++)
	//				{
	//					xMax = max(xMax, vArray[i].position.x);
	//					xMin = min(xMin, vArray[i].position.x);
	//					yMax = max(yMax, vArray[i].position.y);
	//					yMin = min(yMin, vArray[i].position.y);
	//					zMax = max(zMax, vArray[i].position.z);
	//					zMin = min(zMin, vArray[i].position.z);
	//				}

	//				float xCenter = (xMax + xMin) / 2.0f;
	//				float yCenter = (yMax + yMin) / 2.0f;
	//				float zCenter = (zMax + zMin) / 2.0f;
	//				float xSize = xMax - xMin;
	//				float ySize = yMax - yMin;
	//				float zSize = zMax - zMin;
	//				float maxSize = max(max(xSize, ySize), zSize);
	//				float scale = maxSize > 0.00001f ? (4.0f / maxSize) : 1.0f;

	//				modelCenterScale = float4(xCenter, yCenter, zCenter, scale);
	//			}

	//			CreateSB(0, sizeof(ConstBuf::vertex), vertexCount, vArray);
	//			CreateSB(1, sizeof(ConstBuf::index), triangleCount, iArray);

	//			CreateBoneBuffer(device);

	//			loaded = true;
	//			Log("GLTF model ");
	//			Log(name);
	//			Log(" loaded successfully\n");
	//		}
	//		else
	//		{
	//			ConstBuf::gltfAnim::scene.status = "Model load failed";
	//			Log("GLTF model ");
	//			Log(name);
	//			Log(" load failed\n");
	//		}
	//	}

	//	void LoadToShaders() {
	//		BindSB(0);
	//		BindSB(1);
	//	}

	//	inline void SetLookAtYaw(float yaw)
	//	{
	//		ConstBuf::gltfAnim::lookAtConfig.Resolve(joints);

	//		lookYawTarget =
	//			std::clamp(
	//				yaw,
	//				-ConstBuf::gltfAnim::lookAtConfig.maxYaw,
	//				ConstBuf::gltfAnim::lookAtConfig.maxYaw);
	//	}

	//	inline void SetLookAtPitch(float pitch)
	//	{
	//		ConstBuf::gltfAnim::lookAtConfig.Resolve(joints);

	//		lookPitchTarget =
	//			std::clamp(
	//				pitch,
	//				-ConstBuf::gltfAnim::lookAtConfig.maxPitch,
	//				ConstBuf::gltfAnim::lookAtConfig.maxPitch);
	//	}

	//	inline void SetLookAtEnabled(bool enabled)
	//	{
	//		lookAtEnabled = enabled;
	//	}

	//	inline void ResetLookAtPose()
	//	{
	//		lookYawTarget = 0.0f;
	//		lookYawCurrent = 0.0f;

	//		lookPitchTarget = 0.0f;
	//		lookPitchCurrent = 0.0f;
	//	}

	//	inline void ApplyLookAtRotation(float deltaTime)
	//	{
	//		if (!lookAtEnabled || joints.empty())
	//			return;

	//		ConstBuf::gltfAnim::lookAtConfig.Resolve(joints);
	//		if (ConstBuf::gltfAnim::lookAtConfig.headIdx < 0 ||
	//			ConstBuf::gltfAnim::lookAtConfig.headIdx >= static_cast<int>(joints.size()))
	//		{
	//			return;
	//		}

	//		lookYawTarget = std::clamp(
	//			lookYawTarget,
	//			-ConstBuf::gltfAnim::lookAtConfig.maxYaw,
	//			ConstBuf::gltfAnim::lookAtConfig.maxYaw);
	//		lookPitchTarget = std::clamp(
	//			lookPitchTarget,
	//			-ConstBuf::gltfAnim::lookAtConfig.maxPitch,
	//			ConstBuf::gltfAnim::lookAtConfig.maxPitch);

	//		lookYawCurrent = lookYawTarget;
	//		lookPitchCurrent = lookPitchTarget;

	//		::std::vector<int> chain;
	//		int jointIdx = ConstBuf::gltfAnim::lookAtConfig.headIdx;
	//		while (jointIdx >= 0 && jointIdx < static_cast<int>(joints.size()))
	//		{
	//			chain.push_back(jointIdx);
	//			if (jointIdx == ConstBuf::gltfAnim::lookAtConfig.hipsIdx)
	//				break;
	//			jointIdx = joints[jointIdx].parent;
	//		}

	//		if (chain.empty())
	//			return;

	//		const float lastIndex = static_cast<float>(chain.size() - 1);
	//		const float bodyFollowPower = 0.55f;

	//		for (int chainIndex = static_cast<int>(chain.size()) - 1;
	//			chainIndex >= 0;
	//			--chainIndex)
	//		{
	//			jointIdx = chain[chainIndex];

	//			const float linearPosition = lastIndex > 0.0f
	//				? 1.0f - static_cast<float>(chainIndex) / lastIndex
	//				: 1.0f;
	//			const float position = powf(linearPosition, bodyFollowPower);
	//			const float parentLinearPosition = chainIndex + 1 < static_cast<int>(chain.size())
	//				? 1.0f - static_cast<float>(chainIndex + 1) / lastIndex
	//				: 0.0f;
	//			const float parentPosition = powf(parentLinearPosition, bodyFollowPower);
	//			const float segmentWeight = position - parentPosition;

	//			XMMATRIX local = XMLoadFloat4x4(&joints[jointIdx].local);
	//			XMVECTOR scale;
	//			XMVECTOR rotation;
	//			XMVECTOR translation;
	//			if (!XMMatrixDecompose(&scale, &rotation, &translation, local))
	//				continue;

	//			const float yaw = -lookYawTarget * segmentWeight;
	//			const float pitch = lookPitchTarget * segmentWeight;
	//			XMVECTOR qYaw = XMQuaternionRotationAxis(
	//				XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f), yaw);
	//			XMVECTOR qPitch = XMQuaternionRotationAxis(
	//				XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f), pitch);
	//			XMVECTOR delta = XMQuaternionNormalize(XMQuaternionMultiply(qYaw, qPitch));
	//			XMVECTOR newRotation = XMQuaternionNormalize(
	//				XMQuaternionMultiply(rotation, delta));

	//			XMMATRIX newLocal =
	//				XMMatrixScalingFromVector(scale) *
	//				XMMatrixRotationQuaternion(newRotation) *
	//				XMMatrixTranslationFromVector(translation);
	//			XMStoreFloat4x4(&joints[jointIdx].local, newLocal);
	//		}
	//	}

	//	inline bool IsLookAtUpperBodyJoint(int jointIndex)
	//	{
	//		ConstBuf::gltfAnim::lookAtConfig.Resolve(joints);

	//		int current = ConstBuf::gltfAnim::lookAtConfig.headIdx;
	//		while (current >= 0 && current < static_cast<int>(joints.size()))
	//		{
	//			if (current == jointIndex)
	//				return true;
	//			current = joints[current].parent;
	//		}

	//		return false;
	//	}

	//	inline void PlayAnimation(int id, float time = DefaultBlendTime) {
	//		ConstBuf::gltfAnim::AnimationClip& clip = animations[id];

	//		if (clip.isPlaying)
	//			return;

	//		//clip.realWeight = 0.0f;
	//		clip.currentTime = 0.0f;
	//		clip.isPlaying = true;

	//		ConstBuf::interp::Animate(clip.realWeight, 1.0f, time);
	//	}

	//	inline void StopAnimation(int id, float time = DefaultBlendTime) {
	//		ConstBuf::gltfAnim::AnimationClip& clip = animations[id];

	//		if (!clip.isPlaying)
	//			return;

	//		clip.isPlaying = false;

	//		ConstBuf::interp::Animate(clip.realWeight, 0.0f, time);
	//	}

	//	inline void Update(float deltaTime)
	//	{
	//		ResetToBindPose();

	//		if (animations.empty() || joints.empty())
	//		{
	//			BuildBonePalette();
	//			return;
	//		}

	//		// Проверяем, есть ли хоть один играющий клип
	//		bool anyPlaying = false;
	//		for (ConstBuf::gltfAnim::AnimationClip& clip : animations)
	//		{
	//			if ((clip.isPlaying || clip.realWeight > 0.0f) && clip.weight > 0.0f && clip.duration > 0.0f)
	//			{
	//				anyPlaying = true;
	//			}
	//		}

	//		if (!anyPlaying)
	//		{
	//			BuildBonePalette();
	//			return;
	//		}

	//		// Накопители для смешивания
	//		::std::vector<XMVECTOR> accumScale(joints.size(), XMVectorSet(1.0f, 1.0f, 1.0f, 1.0f));
	//		::std::vector<XMVECTOR> accumRotation(joints.size(), XMQuaternionIdentity());
	//		::std::vector<XMVECTOR> accumTranslation(joints.size(), XMVectorZero());
	//		::std::vector<bool> jointAnimated(joints.size(), false);

	//		::std::vector<float> jointWeightSum(joints.size(), 0.0f);

	//		struct OverridePose
	//		{
	//			float priority = 0.0f;
	//			float blend = 0.0f;
	//			::std::vector<XMVECTOR> scale;
	//			::std::vector<XMVECTOR> rotation;
	//			::std::vector<XMVECTOR> translation;
	//			::std::vector<bool> animated;
	//		};

	//		::std::vector<OverridePose> overridePoses;

	//		// Проходим по всем клипам
	//		for (size_t i = 0; i < animations.size(); i++)
	//		{
	//			ConstBuf::gltfAnim::AnimationClip& clip = animations[i];

	//			if ((!clip.isPlaying && clip.realWeight <= 0.0f) || clip.weight <= 0.0f || clip.duration <= 0.0f)
	//			{
	//				continue;
	//			}

	//			// Обновляем время клипа
	//			if (clip.looped)
	//			{
	//				clip.currentTime = fmodf(clip.currentTime + deltaTime * clip.speed, clip.duration);
	//			}
	//			else
	//			{
	//				clip.currentTime += deltaTime * clip.speed;
	//				if (clip.currentTime > clip.duration || clip.currentTime < 0.0f)
	//				{
	//					clip.currentTime = clamp(clip.currentTime, 0.0f, clip.duration);
	//					StopAnimation(i);
	//					//continue;
	//				}
	//			}

	//			const float realWeight = clamp(clip.realWeight, 0.0f, 1.0f);
	//			const bool isOverride = clip.weight > 1.0f;
	//			const float effectiveWeight = clip.weight * realWeight;
	//			if (realWeight <= 0.0f)
	//			{
	//				continue;
	//			}

	//			OverridePose* overridePose = nullptr;
	//			if (isOverride)
	//			{
	//				overridePoses.emplace_back();
	//				overridePose = &overridePoses.back();
	//				overridePose->priority = clip.weight;
	//				overridePose->blend = realWeight;
	//				overridePose->scale.assign(joints.size(), XMVectorSet(1.0f, 1.0f, 1.0f, 1.0f));
	//				overridePose->rotation.assign(joints.size(), XMQuaternionIdentity());
	//				overridePose->translation.assign(joints.size(), XMVectorZero());
	//				overridePose->animated.assign(joints.size(), false);
	//			}

	//			// Для каждого joint в этом клипе
	//			for (size_t jointIdx = 0; jointIdx < joints.size(); ++jointIdx)
	//			{
	//				if (i == 7 && IsLookAtUpperBodyJoint(static_cast<int>(jointIdx)))
	//				{
	//					continue;
	//				}

	//				// Декомпозируем текущую локальную матрицу
	//				XMVECTOR scale = XMVectorSet(1.0f, 1.0f, 1.0f, 1.0f);
	//				XMVECTOR rotation = XMQuaternionIdentity();
	//				XMVECTOR translation = XMVectorZero();
	//				XMVECTOR decompScale, decompRotation, decompTranslation;
	//				const XMMATRIX currentLocal = XMLoadFloat4x4(&joints[jointIdx].local);
	//				if (XMMatrixDecompose(&decompScale, &decompRotation, &decompTranslation, currentLocal))
	//				{
	//					scale = decompScale;
	//					rotation = decompRotation;
	//					translation = decompTranslation;
	//				}

	//				bool animated = false;

	//				// Ищем каналы для этого joint в данном клипе
	//				for (const ConstBuf::gltfAnim::AnimationChannel& channel : clip.channels)
	//				{
	//					if (channel.joint != static_cast<int>(jointIdx) || channel.times.empty() || channel.values.empty())
	//					{
	//						continue;
	//					}

	//					animated = true;

	//					// Поиск ключа
	//					size_t key = 0;
	//					for (size_t i = 0; i + 1 < channel.times.size(); ++i)
	//					{
	//						key = i;
	//						if (clip.currentTime < channel.times[i + 1])
	//						{
	//							break;
	//						}
	//					}

	//					float alpha = 0.0f;
	//					XMVECTOR a = XMLoadFloat4(&channel.values[key]);
	//					XMVECTOR b = a;
	//					if (key + 1 < channel.times.size())
	//					{
	//						const float t0 = channel.times[key];
	//						const float t1 = channel.times[key + 1];
	//						if (t1 - t0 > 0.0001f)
	//						{
	//							alpha = (::std::max)(0.0f, (::std::min)(1.0f, (clip.currentTime - t0) / (t1 - t0)));
	//							b = XMLoadFloat4(&channel.values[key + 1]);
	//						}
	//					}

	//					if (channel.path == ConstBuf::cgltf_animation_path_type_translation)
	//					{
	//						translation = XMVectorLerp(a, b, alpha);
	//					}
	//					else if (channel.path == ConstBuf::cgltf_animation_path_type_rotation)
	//					{
	//						a = XMQuaternionNormalize(a);
	//						b = XMQuaternionNormalize(b);
	//						if (XMVectorGetX(XMQuaternionDot(a, b)) < 0.0f)
	//						{
	//							b = XMVectorNegate(b);
	//						}
	//						rotation = XMQuaternionNormalize(XMQuaternionSlerp(a, b, alpha));
	//					}
	//					else if (channel.path == ConstBuf::cgltf_animation_path_type_scale)
	//					{
	//						//scale = XMVectorLerp(a, b, alpha);
	//						continue;
	//					}
	//				}

	//				if (animated)
	//				{
	//					if (isOverride)
	//					{
	//						overridePose->scale[jointIdx] = scale;
	//						overridePose->rotation[jointIdx] = rotation;
	//						overridePose->translation[jointIdx] = translation;
	//						overridePose->animated[jointIdx] = true;
	//						continue;
	//					}

	//					// Взвешенное смешивание
	//					if (!jointAnimated[jointIdx])
	//					{
	//						accumScale[jointIdx] = scale;
	//						accumRotation[jointIdx] = rotation;
	//						accumTranslation[jointIdx] = translation;
	//						jointAnimated[jointIdx] = true;
	//						jointWeightSum[jointIdx] = effectiveWeight;
	//					}
	//					else
	//					{
	//						float blend = effectiveWeight / (jointWeightSum[jointIdx] + effectiveWeight);
	//						accumTranslation[jointIdx] = XMVectorLerp(accumTranslation[jointIdx], translation, blend);
	//						accumRotation[jointIdx] = XMQuaternionSlerp(accumRotation[jointIdx], rotation, blend);
	//						// Scale не смешиваем — оставляем от первого клипа
	//						jointWeightSum[jointIdx] += effectiveWeight;
	//					}
	//				}
	//			}
	//		}

	//		// Большие веса в этом проекте задают приоритет override-анимаций.
	//		// Применяем их после базового бленда: priority задаёт порядок,
	//		// а realWeight — плавную силу влияния.
	//		::std::stable_sort(overridePoses.begin(), overridePoses.end(),
	//			[](const OverridePose& a, const OverridePose& b)
	//			{
	//				return a.priority < b.priority;
	//			});

	//		for (const OverridePose& pose : overridePoses)
	//		{
	//			for (size_t jointIdx = 0; jointIdx < joints.size(); ++jointIdx)
	//			{
	//				if (!pose.animated[jointIdx])
	//				{
	//					continue;
	//				}

	//				if (!jointAnimated[jointIdx])
	//				{
	//					XMVECTOR currentScale = XMVectorSet(1.0f, 1.0f, 1.0f, 1.0f);
	//					XMVECTOR currentRotation = XMQuaternionIdentity();
	//					XMVECTOR currentTranslation = XMVectorZero();
	//					const bool decomposed = XMMatrixDecompose(
	//						&currentScale,
	//						&currentRotation,
	//						&currentTranslation,
	//						XMLoadFloat4x4(&joints[jointIdx].local));
	//					if (!decomposed)
	//					{
	//						currentScale = XMVectorSet(1.0f, 1.0f, 1.0f, 1.0f);
	//						currentRotation = XMQuaternionIdentity();
	//						currentTranslation = XMVectorZero();
	//					}

	//					accumScale[jointIdx] = currentScale;
	//					accumRotation[jointIdx] = currentRotation;
	//					accumTranslation[jointIdx] = currentTranslation;
	//					jointAnimated[jointIdx] = true;
	//				}

	//				accumScale[jointIdx] = XMVectorLerp(accumScale[jointIdx], pose.scale[jointIdx], pose.blend);
	//				accumRotation[jointIdx] = XMQuaternionSlerp(accumRotation[jointIdx], pose.rotation[jointIdx], pose.blend);
	//				accumTranslation[jointIdx] = XMVectorLerp(accumTranslation[jointIdx], pose.translation[jointIdx], pose.blend);
	//			}
	//		}

	//		/*Log(::std::to_string(totalWeight).c_str());
	//		Log(" | ");
	//		Log(::std::to_string(invTotalWeight).c_str());
	//		Log("\n");*/

	//		// Применяем смешанную позу
	//		for (size_t jointIdx = 0; jointIdx < joints.size(); ++jointIdx)
	//		{
	//			if (!jointAnimated[jointIdx])
	//			{
	//				continue;
	//			}

	//			// Собираем матрицу
	//			const XMMATRIX local = XMMatrixScalingFromVector(accumScale[jointIdx]) *
	//				XMMatrixRotationQuaternion(accumRotation[jointIdx]) *
	//				XMMatrixTranslationFromVector(accumTranslation[jointIdx]);
	//			XMStoreFloat4x4(&joints[jointIdx].local, local);
	//		}

	//		ApplyLookAtRotation(deltaTime);
	//		UpdateGlobalPose();
	//		BuildBonePalette();
	//	}
	//};

	cmd(Show,
		texture geometry,
		texture normals,
		int8u quality,
		int pos_x,
		int pos_y,
		int pos_z,
		int glow
	)
	{
		reflect;

#if EditMode //dynamic limits
		auto r = max(Textures::Texture[(int)in.geometry].size.x, Textures::Texture[(int)in.geometry].size.y);
		auto mipMaps = Textures::Texture[(int)in.geometry].mipMaps;
		cmdParamDesc[cmdCounter - 1].param[2]._min = 0;
		cmdParamDesc[cmdCounter - 1].param[2]._max = max((mipMaps ? (UINT)(_log2(r)) : 0) - 2, 0);
#endif

		int denom = (int)pow(2, (float)in.quality);
		float q = intToFloatDenom;

		int gX = Textures::Texture[(int)in.geometry].size.x / denom;
		int gY = Textures::Texture[(int)in.geometry].size.y / denom;

		vs::objViewer = {

			.params = {
				.model = XMMatrixTranspose(XMMatrixTranslation(in.pos_x / q, in.pos_y / q, in.pos_z / q)),
				.gX = gX,
				.gY = gY,
				.glow_p = (float)in.glow,
			},

			.textures = {
				.positions = in.geometry,
				.normals = in.normals
				},

			.samplers = {
				.sam1Filter = filter::linear,
				.sam1AddressU = addr::wrap,
				.sam1AddressV = addr::clamp
			}
		};

		vs::objViewer.set();

		ps::basic =
		{
			.params = {
				#if EditMode
					.hilight = cmdCounter - 1 == hilightedCmd ? 1.f : 0.f
				#else 
					.hilight = 0.f
				#endif
				}

		};

		ps::basicLow =
		{
			.params = {
				#if EditMode
					.hilight = cmdCounter - 1 == hilightedCmd ? 1.f : 0.f
				#else 
					.hilight = 0.f
				#endif
				}

		};

		if (in.glow == 1)
		{
			ps::basic.set();
		}
		else
		{
			ps::basicLow.set();
		}


		//Drawer::NullDrawer({(int)gX*(int)gY,1});
		if (in.glow == 0)
		{
			Drawer::NullDrawer({ 1, (int)gX * (int)gY / 10394 });
		}
		else
		{
			Drawer::NullDrawer({ 1, (int)gX * (int)gY });
		}


	}



	enum class pMode { point, glow };
	enum class triMode { on, off };

	void psModeSet(pMode mode)
	{
		switch (mode)
		{
		case pMode::point:
		{
			ps::basic = { .params = {.hilight = 0.f } };
			ps::basic.set();
			break;
		}
		case pMode::glow:
		{
			ps::basicLow = { .params = {.hilight = 0.f } };
			ps::basicLow.set();
			break;
		}
		}
	}

	void psModeSet2(pMode mode)
	{
		switch (mode)
		{
		case pMode::point:
		{
			ps::basic2 = { .params = {.hilight = 0.f } };
			ps::basic2.set();
			break;
		}
		case pMode::glow:
		{
			ps::basicLow2 = { .params = {.hilight = 0.f } };
			ps::basicLow2.set();
			break;
		}
		}
	}

	void PillarsHand(int count, int skipper, pMode mode)
	{
		int gX = sqrt(count / skipper);
		int gY = sqrt(count / skipper);

		psModeSet(mode);

		vs::pillarsHand = {
			.params = {
				.model = XMMatrixTranspose(XMMatrixTranslation(0,0,0)),
				.gX = gX,
				.gY = gY,
				.mode = (int)mode,
				.skipper = skipper,
			},
		};

		vs::pillarsHand.set();

		Drawer::NullDrawer({ 1, (int)gX * (int)gY });
	}

	cmd(InsideNebula, int count, int skipper, pMode mode, int r, int g, int b)
	{
		reflect;

		int gX = sqrt(in.count / in.skipper);
		int gY = sqrt(in.count / in.skipper);

		psModeSet(in.mode);

		vs::insideNebula = {
			.params = {
				.model = XMMatrixTranspose(XMMatrixTranslation(0,0,0)),
				.gX = gX,
				.gY = gY,
				.mode = (int)in.mode,
				.skipper = in.skipper,
				.base_color = float4(in.r / 100.,in.g / 100.,in.b / 100.,1)
			},
		};

		vs::insideNebula.set();

		Drawer::NullDrawer({ 1,(int)gX * (int)gY });


	}

	cmd(Blob, int count, int skipper, pMode mode, int r, int g, int b)
	{
		reflect;

		int gX = sqrt(in.count / in.skipper);
		int gY = sqrt(in.count / in.skipper);

		psModeSet(in.mode);

		vs::blob = {
			.params = {
				.model = XMMatrixTranspose(XMMatrixTranslation(0,0,0)),
				.gX = gX,
				.gY = gY,
				.mode = (int)in.mode,
				.skipper = in.skipper,
				.base_color = float4(in.r / 100.,in.g / 100.,in.b / 100.,1)
			},
		};

		vs::blob.set();

		Drawer::NullDrawer({ 1,(int)gX * (int)gY });


	}

	cmd(Pearl, int count, int skipper, pMode mode, int r, int g, int b)
	{
		reflect;

		int gX = sqrt(in.count / in.skipper);
		int gY = sqrt(in.count / in.skipper);

		psModeSet(in.mode);

		vs::pearl = {
			.params = {
				.model = XMMatrixTranspose(XMMatrixTranslation(0,0,0)),
				.gX = gX,
				.gY = gY,
				.mode = (int)in.mode,
				.skipper = in.skipper,
				.base_color = float4(in.r / 100.,in.g / 100.,in.b / 100.,1)
			},
		};

		vs::pearl.set();

		Drawer::NullDrawer({ 1,(int)gX * (int)gY });


	}

	cmd(LeoStar, int count, int skipper, pMode mode, int r, int g, int b)
	{
		reflect;

		int gX = sqrt(in.count / in.skipper);
		int gY = sqrt(in.count / in.skipper);

		psModeSet(in.mode);

		vs::leo = {
			.params = {
				.model = XMMatrixTranspose(XMMatrixTranslation(0,0,0)),
				.gX = gX,
				.gY = gY,
				.mode = (int)in.mode,
				.skipper = in.skipper,
				.base_color = float4(in.r / 100.,in.g / 100.,in.b / 100.,1)
			},
		};

		vs::leo.set();

		Drawer::NullDrawer({ 1,(int)gX * (int)gY });


	}

	cmd(CapStar, int count, int skipper, pMode mode, int r, int g, int b)
	{
		reflect;

		int gX = sqrt(in.count / in.skipper);
		int gY = sqrt(in.count / in.skipper);

		psModeSet(in.mode);

		vs::capriStar = {
			.params = {
				.model = XMMatrixTranspose(XMMatrixTranslation(0,0,0)),
				.gX = gX,
				.gY = gY,
				.mode = (int)in.mode,
				.skipper = in.skipper,
				.base_color = float4(in.r / 100.,in.g / 100.,in.b / 100.,1)
			},
		};

		vs::capriStar.set();

		Drawer::NullDrawer({ 1,(int)gX * (int)gY });


	}



	cmd(Tau, int count, int skipper, pMode mode, int r, int g, int b)
	{
		reflect;

		int gX = sqrt(in.count / in.skipper);
		int gY = sqrt(in.count / in.skipper);

		psModeSet(in.mode);

		vs::Tau = {
			.params = {
				.model = XMMatrixTranspose(XMMatrixTranslation(0,0,0)),
				.gX = gX,
				.gY = gY,
				.mode = (int)in.mode,
				.skipper = in.skipper,
				.base_color = float4(in.r / 100.,in.g / 100.,in.b / 100.,1),
				//.mesh = {
					//#include "girl.h"
					//#include "girl_rand.h"
					//#include "girl_mini.h"
				//}
			},
		};

		vs::Tau.set();

		Drawer::NullDrawer({ 1,(int)gX * (int)gY });


	}

#if EditMode

	dx11::ConstBuf::sbObject HeroMesh;
	dx11::ConstBuf::sbObject BossMesh;
	dx11::ConstBuf::sbObject* MeshPtr = NULL;

	XMMATRIX heroOnRails;
	//XMMATRIX heroWorld;

	void ShowMesh(MeshInstance* obj, int count, int skipper, pMode mode, int r, int g, int b, triMode tMode, int xPos, int yPos, int zPos, int brightness, int tickness, int zoom, int onLineOfs, int jumpCharge, float deltaTime, XMMATRIX* model = nullptr)
	{

		int gX = sqrt(count / skipper);
		int gY = sqrt(count / skipper);

		psModeSet(mode);
		float zm = zoom / 100. + 1;

		float4 centerScale = (obj && obj->asset && obj->asset->loaded) ? obj->asset->modelCenterScale : ConstBuf::gltfAnim::scene.modelCenterScale;
		uint32_t triCnt = (obj && obj->asset && obj->asset->loaded) ? obj->asset->triangleCount : ConstBuf::triangleCount;

		vs::girl = {
			.params =
			{
				.model = model != nullptr ? *model : obj->model,
				.gX = gX,
				.gY = gY,
				.mode = (int)mode,
				.skipper = skipper,
				.base_color = float4(r / 100.,g / 100.,b / 100.,1),
				.colorMultiplier = obj->color,
				.modelPos = float4(xPos / 10000.,yPos / 10000.,zPos / 10000.,0),
				.triCount = float4(triCnt, obj->randomSurfaceSampling ? 1.0f : 0.0f, 0, 0),
				.brightness = float4(brightness,0,0,0),
				.tickness = float4(tickness,0,0,0),
				.modelCenterScale = centerScale,
				.zoom = float4(zm,zm,zm,1),
				.onLineOfs = (float)onLineOfs / 1000.f,
				.jumpCharge = (float)jumpCharge / 100.f,
			},
		};

		if (tMode == triMode::on)
		{
			vs::girl.params.mode = 2;
		}

		vs::girl.set();

		if (obj && obj->asset && obj->asset->loaded) {
			obj->Update(deltaTime); // prev: 1.0f / FRAMES_PER_SECOND
			obj->BindBones(dx11::context);

			obj->LoadToShaders();
		}
		else {
			dx11::ConstBuf::gltfAnim::Update(deltaTime); // prev: 1.0f / FRAMES_PER_SECOND
			dx11::ConstBuf::gltfAnim::BindBones(dx11::context);

			ConstBuf::BindSB(0);
			ConstBuf::BindSB(1);
		}


		if (tMode == triMode::on)
		{
			//dx11::Shaders::resetShader(dx11::Shaders::basic);
			//dx11::Shaders::resetShader(dx11::Shaders::basic);
			Drawer::NullDrawerTri({ count, 1 });
		}
		else
		{
			Drawer::NullDrawer({ 1,(int)gX * (int)gY });
		}


	}

	cmd(Mesh, MeshInstance* obj, int quality, int xPos, int yPos, int zPos, int brightness, int tickness, switcher stencil, int zoom, int onLineOfs, int jumpCharge, float deltaTime, XMMATRIX* model = nullptr)
	{
		reflect;

		int count = 500000;

		DepthBuf::Mode({ depthmode::on });
		BlendMode::Set({
			.mode = blendmode::off,
			.op = blendop::add
			});

		Culling::Set({ cullmode::off });
		if (in.stencil == switcher::on)
		{
			uint32_t triCnt = (in.obj && in.obj->asset && in.obj->asset->loaded) ? in.obj->asset->triangleCount : ConstBuf::triangleCount;
			ShowMesh(in.obj, (int)triCnt, 1, pMode::point, 0, 0, 0, triMode::on, in.xPos, in.yPos, in.zPos, in.brightness, in.tickness, in.zoom, in.onLineOfs, in.jumpCharge, in.deltaTime, in.model);
		}

		Culling::Set({ cullmode::off });
		DepthBuf::Mode({ depthmode::readonly });
		BlendMode::Set({
			.mode = blendmode::on,
			.op = blendop::add
			});

		ShowMesh(in.obj, count, 1, pMode::point, 100, 252, 1400, triMode::off, in.xPos, in.yPos, in.zPos, in.brightness, in.tickness, in.zoom, in.onLineOfs, in.jumpCharge, in.deltaTime, in.model);
	}

#endif

	cmd(RayHit, float4 pos1, float4 pos2)
	{
		reflect;

		Culling::Set({ cullmode::off });
		DepthBuf::Mode({ depthmode::readonly });
		BlendMode::Set({
			.mode = blendmode::on,
			.op = blendop::add
			});

		vs::line = {
			.params = {
				.gX = 1,
				.gY = 1,
				.pos1 = in.pos1,
				.pos2 = in.pos2
			},
		};

		vs::line.set();
		ps::color.set();

		Drawer::NullDrawer({ 1, 1 });
	}

	cmd(ScorpBall, int count, int skipper, pMode mode, int r, int g, int b)
	{
		reflect;

		int gX = sqrt(in.count / in.skipper);
		int gY = sqrt(in.count / in.skipper);

		psModeSet(in.mode);

		vs::scorpBall = {
			.params = {
				.model = XMMatrixTranspose(XMMatrixTranslation(0,0,0)),
				.gX = gX,
				.gY = gY,
				.mode = (int)in.mode,
				.skipper = in.skipper,
				.base_color = float4(in.r / 100.,in.g / 100.,in.b / 100.,1)
			},
		};

		vs::scorpBall.set();

		Drawer::NullDrawer({ 1,(int)gX * (int)gY });


	}

	cmd(Nebula2, int count, int skipper, pMode mode, int r, int g, int b)
	{
		reflect;

		int gX = sqrt(in.count / in.skipper);
		int gY = sqrt(in.count / in.skipper);

		psModeSet(in.mode);

		vs::Nebula2 = {
			.params = {
				.model = XMMatrixTranspose(XMMatrixTranslation(0,0,0)),
				.gX = gX,
				.gY = gY,
				.mode = (int)in.mode,
				.skipper = in.skipper,
				.base_color = float4(in.r / 100.,in.g / 100.,in.b / 100.,1)
			},
		};

		vs::Nebula2.set();

		Drawer::NullDrawer({ 1,(int)gX * (int)gY });


	}

	cmd(vrg, int count, int skipper, pMode mode, int r, int g, int b)
	{
		reflect;

		int gX = sqrt(in.count / in.skipper);
		int gY = sqrt(in.count / in.skipper);

		psModeSet(in.mode);

		XMMATRIX invViewMatrix = XMMatrixInverse(nullptr, XMMatrixTranspose(ConstBuf::camera.view[0]));
		// Позиция камеры находится в 4-й строке инвертированной матрицы (вектор смещения)
		XMVECTOR cameraPos = invViewMatrix.r[3];
		// Если нужно получить отдельные float:
		XMFLOAT3 eye;
		XMStoreFloat3(&eye, cameraPos);

		XMVECTOR cameraLookAtVec = XMVector3Normalize(invViewMatrix.r[2]);

		// Сохраняем в структуру XMFLOAT3 для передачи в Shader Constants / Constant Buffer
		XMFLOAT3 cameraForward;
		XMStoreFloat3(&cameraForward, cameraLookAtVec);

		// 1. Извлекаем и нормализуем вектор Right (1-я строка инвертированной матрицы)
		XMVECTOR cameraRightVec = XMVector3Normalize(invViewMatrix.r[0]);

		// 2. Извлекаем и нормализуем вектор Up (2-я строка инвертированной матрицы)
		XMVECTOR cameraUpVec = XMVector3Normalize(invViewMatrix.r[1]);

		// Сохраняем в структуры XMFLOAT3 для передачи в ваш Constant Buffer
		XMFLOAT3 cameraRight;
		XMStoreFloat3(&cameraRight, cameraRightVec);

		XMFLOAT3 cameraUp;
		XMStoreFloat3(&cameraUp, cameraUpVec);

		vs::Virgo = {
			.params = {
				.model = XMMatrixTranspose(XMMatrixTranslation(0,0,0)),
				.gX = gX,
				.gY = gY,
				.mode = (int)in.mode,
				.skipper = in.skipper,
				.base_color = float4(in.r / 100.,in.g / 100.,in.b / 100.,1),
				.eye = float4(eye.x,eye.y,eye.z,0),
				.forward = float4(cameraForward.x,cameraForward.y,cameraForward.z,0),
				.up = float4(cameraUp.x,cameraUp.y,cameraUp.z,0),
				.right = float4(cameraRight.x,cameraRight.y,cameraRight.z,0),
			},
		};

		vs::Virgo.set();

		Drawer::NullDrawer({ 1,(int)gX * (int)gY });


	}

	const int smoothPointMAX = 1000;

	struct starline {
		float4 baseColor;
		float4 basePoint[4000];
		float4 point[smoothPointMAX];
		float4 upVector[smoothPointMAX];
		int basePointCount = 0;
		int pointCount = 0;
		int startBendPoints = 0;
		int endBendPoints = 0;

		bool HasBendAt(bool forward) const { return (forward ? endBendPoints : startBendPoints) > 0; }

		XMFLOAT3 aabbMin; // Минимальные координаты AABB (Axis-Aligned Bounding Box)
		XMFLOAT3 aabbMax; // Максимальные координаты AABB (Axis-Aligned Bounding Box)
		bool aabbValid = false; // Флаг, указывающий, что AABB был вычислен и действителен
	};

	struct {
		starline line[3000];
		int lineCount = 0;
	} starLineList;

	int currentLine = -1;
	int currentPoint = 0;

	cmd(SetLineCount, int lineCount)
	{
		reflect;
		starLineList.lineCount = in.lineCount;
	}

	const int denom = 1;

	cmd(SetPointPosInLine, int line, int point, int x, int y, int z, int a)
	{
		reflect;
		starLineList.line[in.line].basePoint[in.point] = float4(in.x / (float)denom, in.y / (float)denom, in.z / (float)denom, in.a);
	}

	cmd(AddPointToLine, int x, int y, int z, int a = 0)
	{
		reflect;
		starLineList.line[currentLine].basePoint[currentPoint++] = float4(in.x / (float)denom, in.y / (float)denom, in.z / (float)denom, in.a);
		starLineList.line[currentLine].basePointCount = currentPoint;
	}

	void AddPoint(float4 p)
	{
		starLineList.line[currentLine].basePoint[currentPoint++] = p;
		starLineList.line[currentLine].basePointCount = currentPoint;
	}





	void smoothStarline(starline& line) {
		line.pointCount = 0; // Сбрасываем старый результат сглаживания

		const int first = line.startBendPoints;
		const int last = line.basePointCount - 1 - line.endBendPoints;
		float totalLength = 0;
		for (int i = first; i < last; i++)
		{
			totalLength += distance(line.basePoint[i], line.basePoint[i + 1]);
		}

		int stepsPerSegment = totalLength / 25.;
		if (stepsPerSegment < 2) stepsPerSegment = 2;

		// Если исходных точек недостаточно для сглаживания или шаг некорректен
		if (last <= first || line.basePointCount >= smoothPointMAX) {
			// Просто копируем исходные точки в результирующий массив
			int limit = (line.basePointCount > smoothPointMAX) ? smoothPointMAX : line.basePointCount;
			for (int i = 0; i < limit; ++i) {
				line.point[i] = line.basePoint[i];
			}
			line.pointCount = limit;
			return;
		}

		// Проходим по сегментам между исходными точками basePoint
		// Keep the sampled end arcs out of Catmull-Rom and reserve space for both.
		const int capacity = smoothPointMAX - first - line.endBendPoints - 1;
		stepsPerSegment = (std::min)(stepsPerSegment, capacity / (last - first));
		for (int i = 0; i < first; ++i)
			line.point[line.pointCount++] = line.basePoint[i];

		for (int i = first; i < last; ++i) {
			// Формируем 4 опорные точки для Кэтмулла-Рома (с виртуальным продлением на краях)
			float4 p0 = (i == first) ? line.basePoint[i] : line.basePoint[i - 1];
			float4 p1 = line.basePoint[i];
			float4 p2 = line.basePoint[i + 1];
			float4 p3 = (i + 1 == last) ? line.basePoint[i + 1] : line.basePoint[i + 2];

			// Генерируем промежуточные точки внутри текущего сегмента
			for (int step = 0; step < stepsPerSegment; ++step) {
				// Защита от переполнения жестко ограниченного массива point[100]
				if (line.pointCount >= smoothPointMAX) {
					return;
				}

				float t = (float)step / (float)stepsPerSegment;
				line.point[line.pointCount] = catmullRom(p0, p1, p2, p3, t);
				line.pointCount++;
			}
		}

		// Добавляем финальную опорную точку, чтобы линия завершилась корректно
		for (int i = last; i < line.basePointCount && line.pointCount < smoothPointMAX; ++i) {
			line.point[line.pointCount] = line.basePoint[i];
			line.pointCount++;
		}
	}

	void BuildLineAABB(starline& line) // Функция для вычисления AABB (Axis-Aligned Bounding Box) линии
	{
		if (line.pointCount <= 0)
		{
			line.aabbValid = false;
			OutputDebugStringA("BuildLineAABB: pointCount <= 0, skipping\n");
			return;
		}

		float minX = line.point[0].x;
		float minY = line.point[0].y;
		float minZ = line.point[0].z;

		float maxX = line.point[0].x;
		float maxY = line.point[0].y;
		float maxZ = line.point[0].z;

		for (int i = 1; i < line.pointCount; ++i)
		{
			const float4& p = line.point[i];

			minX = min(minX, p.x);
			minY = min(minY, p.y);
			minZ = min(minZ, p.z);

			maxX = max(maxX, p.x);
			maxY = max(maxY, p.y);
			maxZ = max(maxZ, p.z);
		}

		line.aabbMin = XMFLOAT3(minX, minY, minZ);
		line.aabbMax = XMFLOAT3(maxX, maxY, maxZ);

		line.aabbValid = true;

		/*char buf[256];
		sprintf_s(buf, sizeof(buf), "BuildLineAABB: OK pointCount=%d min=(%.1f,%.1f,%.1f) max=(%.1f,%.1f,%.1f)\n",
			line.pointCount, minX, minY, minZ, maxX, maxY, maxZ);
		OutputDebugStringA(buf);*/
	}

	void Starline(starline& line, int stepsPerSegment) {
		line.pointCount = 0; // Сбрасываем старый результат сглаживания

		// Проходим по сегментам между исходными точками basePoint
		for (int i = 0; i < line.basePointCount - 1; ++i) {

			// Генерируем промежуточные точки внутри текущего сегмента
			for (int step = 0; step < stepsPerSegment; ++step) {
				// Защита от переполнения жестко ограниченного массива point[100]
				if (line.pointCount >= smoothPointMAX) {
					return;
				}

				float t = (float)step / (float)stepsPerSegment;
				line.point[line.pointCount] = lerp3(line.basePoint[i], line.basePoint[i + 1], t);
				line.pointCount++;
			}
		}

		// Добавляем финальную опорную точку, чтобы линия завершилась корректно
		if (line.pointCount < smoothPointMAX) {
			line.point[line.pointCount] = line.basePoint[line.basePointCount - 1];
			line.pointCount++;
		}
	}


	// Функция плавной интерполяции (Smoothstep / Fade)
	inline float perlin_fade(float t) {
		return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
	}

	// Линейная интерполяция
	inline float perlin_lerp(float t, float a, float b) {
		return a + t * (b - a);
	}

	// Вычисление скалярного произведения с градиентным вектором
	inline float perlin_grad(int hash, float x, float y, float z) {
		int h = hash & 15;
		float u = h < 8 ? x : y;
		float v = h < 4 ? y : (h == 12 || h == 14 ? x : z);
		return ((h & 1) == 0 ? u : -u) + ((h & 2) == 0 ? v : -v);
	}

	// Вспомогательная функция для получения одного скалярного значения шума
	float GetSinglePerlinNoise3D(float x, float y, float z) {
		// Таблица перестановок Перлина (повторена дважды, чтобы избежать выхода за границы при +1)
		static const int p[512] = {
			151,160,137,91,90,15,131,13,201,95,96,53,194,233,7,225,140,36,103,30,69,142,8,99,37,240,21,10,23,
			190,6,148,247,120,234,75,0,26,56,62,94,252,219,203,117,35,11,32,57,177,33,88,237,149,56,87,174,20,
			125,136,171,168,68,175,74,165,71,134,139,48,27,166,77,146,158,231,83,111,229,122,60,211,133,230,220,
			105,92,41,55,46,245,40,244,102,143,54,65,25,63,161,1,216,80,73,209,76,132,187,208,89,18,169,200,196,
			135,130,116,188,159,86,164,100,109,198,173,186,3,64,52,217,226,250,124,123,5,202,38,147,118,126,255,
			82,85,212,207,206,59,227,47,16,58,17,182,189,28,42,223,183,170,213,119,248,152,2,44,154,163,70,221,
			153,101,155,167,43,172,9,129,22,39,253,19,98,108,110,79,113,224,232,178,185,112,104,218,246,97,228,
			251,34,242,193,238,210,144,12,191,179,162,241,81,51,145,235,249,14,239,107,49,192,214,31,181,199,106,
			157,184,84,204,176,115,121,50,45,127,4,150,254,138,236,205,93,222,114,67,29,24,72,243,141,128,195,78,
			66,215,61,156,180,
			// Повторение массива
			151,160,137,91,90,15,131,13,201,95,96,53,194,233,7,225,140,36,103,30,69,142,8,99,37,240,21,10,23,
			190,6,148,247,120,234,75,0,26,56,62,94,252,219,203,117,35,11,32,57,177,33,88,237,149,56,87,174,20,
			125,136,171,168,68,175,74,165,71,134,139,48,27,166,77,146,158,231,83,111,229,122,60,211,133,230,220,
			105,92,41,55,46,245,40,244,102,143,54,65,25,63,161,1,216,80,73,209,76,132,187,208,89,18,169,200,196,
			135,130,116,188,159,86,164,100,109,198,173,186,3,64,52,217,226,250,124,123,5,202,38,147,118,126,255,
			82,85,212,207,206,59,227,47,16,58,17,182,189,28,42,223,183,170,213,119,248,152,2,44,154,163,70,221,
			153,101,155,167,43,172,9,129,22,39,253,19,98,108,110,79,113,224,232,178,185,112,104,218,246,97,228,
			251,34,242,193,238,210,144,12,191,179,162,241,81,51,145,235,249,14,239,107,49,192,214,31,181,199,106,
			157,184,84,204,176,115,121,50,45,127,4,150,254,138,236,205,93,222,114,67,29,24,72,243,141,128,195,78,
			66,215,61,156,180
		};

		int X = static_cast<int>(::std::floor(x)) & 255;
		int Y = static_cast<int>(::std::floor(y)) & 255;
		int Z = static_cast<int>(::std::floor(z)) & 255;

		x -= ::std::floor(x);
		y -= ::std::floor(y);
		z -= ::std::floor(z);

		float u = perlin_fade(x);
		float v = perlin_fade(y);
		float w = perlin_fade(z);

		int A = p[X] + Y;
		int AA = p[A] + Z;
		int AB = p[A + 1] + Z;
		int B = p[X + 1] + Y;
		int BA = p[B] + Z;
		int BB = p[B + 1] + Z;

		return perlin_lerp(w, perlin_lerp(v, perlin_lerp(u, perlin_grad(p[AA], x, y, z),
			perlin_grad(p[BA], x - 1, y, z)),
			perlin_lerp(u, perlin_grad(p[AB], x, y - 1, z),
				perlin_grad(p[BB], x - 1, y - 1, z))),
			perlin_lerp(v, perlin_lerp(u, perlin_grad(p[AA + 1], x, y, z - 1),
				perlin_grad(p[BA + 1], x - 1, y, z - 1)),
				perlin_lerp(u, perlin_grad(p[AB + 1], x, y - 1, z - 1),
					perlin_grad(p[BB + 1], x - 1, y - 1, z - 1))));
	}

	// Целевая функция, принимающая три аргумента и возвращающая XMVECTOR
	XMVECTOR GetPerlinNoiseVector3(float x, float y, float z) {
		// Смещаем координаты для каждого канала, чтобы значения X, Y и Z не дублировали друг друга
		float nx = GetSinglePerlinNoise3D(x, y, z);
		float ny = GetSinglePerlinNoise3D(x + 31.415f, y + 58.271f, z + 93.123f);
		float nz = GetSinglePerlinNoise3D(x + 115.53f, y + 213.91f, z + 351.67f);

		// Возвращаем упакованный в SIMD-регистр вектор (компонента W = 0.0f)
		return XMVectorSet(nx, ny, nz, 0.0f);
	}

	// Постобработка линии: зафиксированные концы + искривления в середине.
	void PostProcessLine(starline& line, double coefficient) // <-- float изменён на double
	{
		// Защита от вырожденных линий (нужно хотя бы 4 точки для волн и сглаживания)
		// и от нулевого/отрицательного коэффициента искажений.
		if (line.pointCount < 4 || coefficient <= 0.0) // <-- 0.0f изменено на 0.0
			return;

		// ========================================================================
		// ПАРАМЕТРЫ ЭФФЕКТОВ (крути их для настройки внешнего вида)
		// ========================================================================
		const double bendFreq = 1.7;                        // Частота крупных изгибов
		const double bendAmp = 40.0 * coefficient;          // Амплитуда изгибов в стороны
		const double bendUpAmp = 24.0 * coefficient;        // Амплитуда изгибов вверх-вниз

		const double rollFreq = 1.2;                        // Частота крена вокруг оси пути
		const double rollAmp = (double)XMConvertToRadians(32.0f);    // Максимальный угол крена (32 градуса)

		const double roughFreq = 6.0;                       // Частота мелкой дрожи
		const double roughAmp = 2.0 * coefficient;          // Амплитуда мелкой дрожи

		const int N = line.pointCount;                      // Кэшируем количество точек

		// ========================================================================
		// ШАГ 1: ВЫЧИСЛЕНИЕ ТАНГЕНСОВ (направлений линии)
		// ========================================================================
		std::vector<XMVECTOR> tangents(N);
		const int R = 5; // Радиус окна: берем точки на расстоянии 5, чтобы сгладить микроповороты
		for (int i = 0; i < N; ++i) {
			int a = max(0, i - R);      // Индекс левой границы окна
			int b = min(N - 1, i + R);  // Индекс правой границы окна

			// Вектор направления от точки A к точке B
			XMVECTOR t = XMVectorSubtract(F2V(line.point[b]), F2V(line.point[a]));
			float lenSq = XMVectorGetX(XMVector3LengthSq(t));

			// Нормализуем. Если точки совпали (длина ~0), ставим дефолтный вектор (0,0,1)
			tangents[i] = (lenSq > 1e-8f) ? XMVector3Normalize(t)
				: XMVectorSet(0, 0, 1, 0);
		}

		// ========================================================================
		// ШАГ 1.5: СГЛАЖИВАНИЕ ТАНГЕНСОВ (Лапласиан, 2 прохода)
		// ========================================================================
		std::vector<XMVECTOR> tangentsSmoothed(N);
		for (int pass = 0; pass < 2; ++pass) {
			for (int i = 0; i < N; ++i) {
				// Берем соседние тангенсы (используем (::std::max) чтобы обойти макрос max)
				XMVECTOR a = tangents[(::std::max)(0, i - 1)];
				XMVECTOR b = tangents[i];
				XMVECTOR c = tangents[(::std::min)(N - 1, i + 1)];

				// Взвешенное среднее (1:2:1), где текущий тангенс весит больше
				XMVECTOR avg = XMVectorAdd(XMVectorAdd(a, c), XMVectorScale(b, 2.0f));

				// Усредненный вектор теряет длину 1, поэтому нормализуем обратно
				tangentsSmoothed[i] = XMVector3Normalize(XMVectorScale(avg, 0.25f));
			}
			// Копируем результат для следующего прохода и дальнейшего использования
			tangents = tangentsSmoothed;
		}

		// ========================================================================
		// ШАГ 2: ПАРАЛЛЕЛЬНЫЙ ПЕРЕНОС (строим базис Up/Side вдоль линии)
		// ========================================================================
		XMVECTOR prevTangent = tangents[0];
		XMVECTOR refUp;

		// Находим начальный вектор "вверх", перпендикулярный первому тангенсу
		{
			XMVECTOR world = XMVectorSet(0, 1, 0, 0);
			// Проекция мирового Up на тангенс
			XMVECTOR proj = XMVectorMultiply(prevTangent, XMVectorReplicate(XMVectorGetX(XMVector3Dot(world, prevTangent))));
			XMVECTOR perp = XMVectorSubtract(world, proj);

			// Если тангенс смотрит строго вверх (длина ~0), берем резервный вектор (1,0,0)
			if (XMVectorGetX(XMVector3LengthSq(perp)) < 1e-6f)
				perp = XMVectorSet(1, 0, 0, 0) - prevTangent * XMVectorGetX(XMVector3Dot(XMVectorSet(1, 0, 0, 0), prevTangent));

			refUp = XMVector3Normalize(perp);
		}

		std::vector<XMVECTOR> ups(N);
		ups[0] = refUp;

		// Идем вдоль линии и плавно поворачиваем вектор Up вместе с поворотом тангенса
		for (int i = 1; i < N; ++i) {
			XMVECTOR currTangent = tangents[i];
			// Ось, вокруг которой повернулся тангенс (векторное произведение)
			XMVECTOR axis = XMVector3Cross(prevTangent, currTangent);
			float axisLenSq = XMVectorGetX(XMVector3LengthSq(axis));

			// Если тангенс действительно повернулся
			if (axisLenSq > 1e-8f) {
				float dot = clamp(XMVectorGetX(XMVector3Dot(prevTangent, currTangent)), -1.0f, 1.0f);
				float angle = acosf(dot);
				// Создаем кватернион поворота и применяем его к вектору Up
				XMVECTOR rot = XMQuaternionRotationAxis(XMVector3Normalize(axis), angle);
				refUp = XMVector3Rotate(refUp, rot);
			}

			// Ортогонализация Грамма-Шмидта (убираем накопление ошибки float)
			XMVECTOR proj = XMVectorMultiply(currTangent, XMVectorReplicate(XMVectorGetX(XMVector3Dot(refUp, currTangent))));
			refUp = XMVector3Normalize(XMVectorSubtract(refUp, proj));

			ups[i] = refUp;
			prevTangent = currTangent;
		}

		// ========================================================================
		// ШАГ 3: НАЛОЖЕНИЕ ЭФФЕКТОВ (Bend, Roll, Roughness)
		// ========================================================================
		for (int i = 1; i < N - 1; ++i) { // Пропускаем концы (0 и N-1)
			const double t = (double)i / (double)(N - 1); // <-- float изменён на double (Нормализованный параметр 0..1)

			// Окно: 0 на концах, 1 в середине. Гарантирует, что концы останутся на месте.
			const double w = sin(PI * t); // <-- sinf заменён на sin, float на double
			if (w < 0.001) continue;

			XMVECTOR tangent = tangents[i];
			XMVECTOR up = ups[i];
			XMVECTOR side = XMVector3Normalize(XMVector3Cross(up, tangent)); // Вектор "вправо"

			// --- ROLL (крен вокруг касательной) ---
			// Используем шум Перлина со смещением фазы, чтобы крен не совпадал с изгибами
			double rollAngle = (double)GetSinglePerlinNoise3D((float)(t * rollFreq), 7.3f, 0.0f) * rollAmp * w; // <-- double
			XMVECTOR rotQ = XMQuaternionRotationAxis(tangent, (float)rollAngle); // <-- каст в float для XM
			up = XMVector3Rotate(up, rotQ);
			side = XMVector3Normalize(XMVector3Cross(up, tangent)); // Пересчитываем Side после крена

			// --- BEND (изгибы) ---
			// Используем 2 канала шума: один для смещения вбок, другой для смещения вверх
			XMVECTOR n = GetPerlinNoiseVector3((float)(t * bendFreq), 0.0f, 0.0f);
			double offSide = (double)XMVectorGetX(n) * bendAmp * w; // <-- double
			double offUp = (double)XMVectorGetY(n) * bendUpAmp * w; // <-- double

			// --- ROUGHNESS (мелкая дрожь) ---
			double rough = (double)GetSinglePerlinNoise3D((float)(t * roughFreq), 31.7f, 0.0f) * roughAmp * w; // <-- double

			// Итоговое смещение по Side
			double totalSide = offSide + rough; // <-- double

			// Применяем смещения к позиции точки в мировых координатах (каст в float только при записи)
			line.point[i].x += (float)((double)XMVectorGetX(side) * totalSide + (double)XMVectorGetX(up) * offUp);
			line.point[i].y += (float)((double)XMVectorGetY(side) * totalSide + (double)XMVectorGetY(up) * offUp);
			line.point[i].z += (float)((double)XMVectorGetZ(side) * totalSide + (double)XMVectorGetZ(up) * offUp);

			// Сохраняем вектор Up для героя (чтобы он правильно ориентировался на кренах)
			line.upVector[i] = V2F(up);
		}

		// ========================================================================
		// ШАГ 4: ОКРУГЛЕНИЕ УГЛОВ (Chaikin, 2 прохода)
		// ========================================================================
		// Срезает острые углы, не сжимая линию.
		{
			const int passes = 2;

			for (int pass = 0; pass < passes; ++pass) {
				const int M = line.pointCount;

				// Предохранитель: каждый проход удваивает точки. Если памяти не хватит — выходим.
				if (M * 2 + 2 > smoothPointMAX) break;

				// Копируем текущие точки в локальные буферы для безопасного чтения
				std::vector<XMVECTOR> src(M), srcUp(M);
				for (int i = 0; i < M; ++i) {
					src[i] = F2V(line.point[i]);
					srcUp[i] = F2V(line.upVector[i]);
				}

				std::vector<XMVECTOR> dst, dstUp;
				dst.reserve((M - 1) * 2 + 2);
				dstUp.reserve((M - 1) * 2 + 2);

				// Первую точку оставляем как есть (фиксируем начало)
				dst.push_back(src[0]);
				dstUp.push_back(srcUp[0]);

				// Для каждого сегмента добавляем две новые точки (на 25% и 75% пути)
				for (int i = 0; i + 1 < M; ++i) {
					dst.push_back(XMVectorLerp(src[i], src[i + 1], 0.25f));
					dstUp.push_back(XMVectorLerp(srcUp[i], srcUp[i + 1], 0.25f));

					dst.push_back(XMVectorLerp(src[i], src[i + 1], 0.75f));
					dstUp.push_back(XMVectorLerp(srcUp[i], srcUp[i + 1], 0.75f));
				}

				// Последнюю точку оставляем как есть (фиксируем конец)
				dst.push_back(src[M - 1]);
				dstUp.push_back(srcUp[M - 1]);

				// Записываем новые точки обратно в starline
				const int newCount = (int)dst.size();
				for (int i = 0; i < newCount; ++i) {
					line.point[i] = V2F(dst[i]);
					line.upVector[i] = V2F(dstUp[i]);
				}
				line.pointCount = newCount; // Обновляем количество точек для следующего прохода
			}
		}
	}


	void NewLine()
	{
		currentLine++;
		currentPoint = 0;
		starLineList.lineCount = currentLine + 1;
	}

	cmd(NewStar, int x, int y, int z, int rad, int r, int g, int b, int brightness)
	{
		reflect;

		currentLine++;
		currentPoint = 0;
		starLineList.lineCount = currentLine + 1;

		starLineList.line[currentLine].baseColor = float4(in.r / 100.f, in.g / 100.f, in.b / 100.f, in.brightness / 100.f);
		starLineList.line[currentLine].basePoint[0] = float4(in.x / (float)denom, in.y / (float)denom, in.z / (float)denom, in.rad / (float)denom);
		starLineList.line[currentLine].startBendPoints = starLineList.line[currentLine].endBendPoints = 0;
		starLineList.line[currentLine].basePointCount = 1;

		starLineList.line[currentLine].point[0] = starLineList.line[currentLine].basePoint[0];
		starLineList.line[currentLine].pointCount = 1;
	}

	float4 gemini[] = {

		// Pollux Line (Right Branch)
		{  0.95f,  0.72f,  0.0f,  0.0f }, // Pollux
		{  0.58f,  0.41f,  0.0f,  1.0f }, // Wasat
		{  0.21f,  0.12f,  0.0f,  2.0f }, // Mebsuta
		{ -0.25f, -0.28f,  0.0f,  3.0f }, // Mekbuda
		{ -0.68f, -0.65f,  0.0f,  4.0f }, // Alhena
		{ -0.92f, -0.85f,  0.0f,  5.0f }, // Alzirr

		// Castor Line (Left Branch)
		{  0.88f,  0.91f,  0.0f,  6.0f }, // Castor
		{  0.45f,  0.62f,  0.0f,  7.0f }, // Kappa Gem
		{  0.12f,  0.35f,  0.0f,  8.0f }, // Upsilon Gem
		{ -0.18f,  0.08f,  0.0f,  9.0f }, // Propus
		{ -0.52f, -0.22f,  0.0f, 10.0f }, // Tejat Posterior
		{ -0.75f, -0.45f,  0.0f, 11.0f }, // Tejat Prior

		// Connecting stars
		{  0.32f,  0.18f,  0.0f, 12.0f }, // Lambda Gem
		{  0.05f,  0.55f,  0.0f, 13.0f }, // Tau Gem
		{ -0.15f,  0.42f,  0.0f, 14.0f }, // Theta Gem
		{ -0.42f,  0.22f,  0.0f, 15.0f }, // Nu Gem
		{ -0.85f, -0.12f,  0.0f, 16.0f }  // 1 Gem
	};

	void genSegment(float4 start, float4 end)
	{
		NewLine();
		int seg = distance(start, end) * 20.;
		if (seg == 0) seg += 2;
		for (int k = 0; k <= seg; k++)
		{
			float4 p = lerp3(start, end, k / (float)seg);

			float rs = .02 * sin((k / (float)seg) * PI);
			p.x += getRandFloat() * rs;
			p.y += getRandFloat() * rs;
			p.z += getRandFloat() * rs;

			// Масштабируем координаты точек для игрового мира
			float scale = 600;
			p.x *= scale;
			p.y *= scale;
			p.z *= scale;

			AddPoint(p);
		}
	}

	//поменял название чтобы просто выключить из обработки
	void initPatches1(float pathTime)
	{
		// init maze
		currentLine = -1;
		// 
		//-----------------------------------------
		//-----------start user space--------------

		int starsCount = sizeof(gemini) / sizeof(float4);

		srand(100);

		/*for (int i = 0; i < starsCount; i++)
		{
			gemini[i].z = getRandFloat();
		}

		genSegment(gemini[0], gemini[1]);
		genSegment(gemini[1], gemini[2]);
		genSegment(gemini[2], gemini[3]);
		genSegment(gemini[3], gemini[4]);
		genSegment(gemini[4], gemini[5]);
		genSegment(gemini[6], gemini[7]);
		genSegment(gemini[7], gemini[8]);
		genSegment(gemini[8], gemini[8]);
		genSegment(gemini[9], gemini[10]);
		genSegment(gemini[10], gemini[11]);
		genSegment(gemini[0], gemini[6]);
		genSegment(gemini[7], gemini[12]);
		genSegment(gemini[12], gemini[13]);
		genSegment(gemini[13], gemini[14]);
		genSegment(gemini[14], gemini[15]);
		genSegment(gemini[10], gemini[16]);
		*/


		//#define Actual
#ifdef Actual
		NewLine();
		AddPointToLine({ 0,0,0 });
		AddPointToLine({ 100,0,0 });
		AddPointToLine({ 200,0,0 });
		AddPointToLine({ 200,110,0 });
		AddPointToLine({ 100,110,0 });
		AddPointToLine({ 0,10,0 });

		NewLine();
		AddPointToLine({ 0,0,3 });
		AddPointToLine({ 100,0,10 });
		AddPointToLine({ 200,0,13 });
		AddPointToLine({ 200,110,13 });
		AddPointToLine({ 100,110,3 });
		AddPointToLine({ 0,10,3 });
#endif

		//#define TishaOld
#ifdef TishaOld


		AddPointToLine({ -6, 643,  24 });
		AddPointToLine({ -5, 668,  18 });
		AddPointToLine({ 2, 716,  21 });
		AddPointToLine({ -1, 719,   -22 });

		NewLine();
		AddPointToLine({ 38, 748,   7 });
		AddPointToLine({ -3, 713,   9 });
		AddPointToLine({ -7, 749,  14 });
		AddPointToLine({ -8, 772,  20 });
		AddPointToLine({ -3, 790,  25 });
		AddPointToLine({ 3, 821,  27 });
		AddPointToLine({ 8, 838,  25 });
		AddPointToLine({ 11, 863,  21 });
		AddPointToLine({ 10, 886,  16 });
		AddPointToLine({ 7, 913,  11 });
		AddPointToLine({ 2, 938,   7 });
		AddPointToLine({ -1, 964,   5 });

		NewLine();
		AddPointToLine({ -6, 983,   7 });
		AddPointToLine({ -8,1008,  11 });
		AddPointToLine({ -5,1033,  15 });
		AddPointToLine({ 0,1058,  17 });
		AddPointToLine({ 5,1083,  16 });
		AddPointToLine({ 8,1108,  13 });
		AddPointToLine({ 9,1133,   9 });
		AddPointToLine({ 8,1158,   5 });
		AddPointToLine({ 6,1183,   2 });
		AddPointToLine({ 5,1202,   0 });


		// ============================================================
		// Л2 — бывшие 3 линии
		// ============================================================

		NewLine();
		AddPointToLine({ -6, 469, 16 });
		AddPointToLine({ -8, 493, 21 });
		AddPointToLine({ -6, 518, 27 });
		AddPointToLine({ -2, 543, 32 });
		AddPointToLine({ 3, 568, 35 });
		AddPointToLine({ 7, 593, 34 });
		AddPointToLine({ 7, 618, 30 });
		AddPointToLine({ 4, 643, 24 });
		AddPointToLine({ -1,668, 18 });
		AddPointToLine({ -4,696, 14 });

		NewLine();
		AddPointToLine({ -27,734,15 });
		AddPointToLine({ -8,732,19 });
		AddPointToLine({ -4,753,25 });
		AddPointToLine({ 1,785,30 });
		AddPointToLine({ 5,813,32 });
		AddPointToLine({ 7,838,30 });
		AddPointToLine({ 4,863,26 });
		AddPointToLine({ 0,888,21 });
		AddPointToLine({ -4,913,16 });
		AddPointToLine({ -5,939,12 });

		NewLine();
		AddPointToLine({ -1,959,10 });
		AddPointToLine({ 4,983,12 });
		AddPointToLine({ 8,1008,16 });
		AddPointToLine({ 9,1033,20 });
		AddPointToLine({ 7,1058,22 });
		AddPointToLine({ 3,1083,21 });
		AddPointToLine({ -1,1108,18 });
		AddPointToLine({ -4,1133,14 });
		AddPointToLine({ -5,1158,10 });
		AddPointToLine({ -4,1183, 7 });
		AddPointToLine({ 23,1250, 22 });


		// ============================================================
		// Л3
		// ============================================================

		NewLine();
		AddPointToLine({ -8,485,19 });
		AddPointToLine({ -9,513,24 });
		AddPointToLine({ -8,538,29 });
		AddPointToLine({ -4,563,34 });
		AddPointToLine({ 1,588,36 });
		AddPointToLine({ 5,613,34 });
		AddPointToLine({ 7,638,29 });
		AddPointToLine({ 6,663,23 });
		AddPointToLine({ 3,688,18 });
		AddPointToLine({ -1,713,15 });

		NewLine();
		AddPointToLine({ -8,732,18 });
		AddPointToLine({ -9,758,23 });
		AddPointToLine({ -5,783,28 });
		AddPointToLine({ 0,808,31 });
		AddPointToLine({ 4,833,29 });
		AddPointToLine({ 6,858,25 });
		AddPointToLine({ 5,883,20 });
		AddPointToLine({ 1,908,15 });
		AddPointToLine({ -3,933,10 });
		AddPointToLine({ -6,960, 7 });

		NewLine();
		AddPointToLine({ -7,983, 8 });
		AddPointToLine({ -6,1008,12 });
		AddPointToLine({ -3,1033,16 });
		AddPointToLine({ 1,1058,18 });
		AddPointToLine({ 4,1083,17 });
		AddPointToLine({ 5,1108,14 });
		AddPointToLine({ 3,1133,10 });
		AddPointToLine({ -1,1158, 6 });
		AddPointToLine({ -4,1183, 3 });
		AddPointToLine({ -5,1208, 0 });


		// ============================================================
		// Л4
		// ============================================================

		NewLine();
		AddPointToLine({ -7,738,14 });
		AddPointToLine({ -9,763,19 });
		AddPointToLine({ -5,788,24 });
		AddPointToLine({ 0,813,26 });
		AddPointToLine({ 5,838,23 });
		AddPointToLine({ 8,863,19 });
		AddPointToLine({ 9,888,14 });
		AddPointToLine({ 7,913, 9 });
		AddPointToLine({ 4,938, 5 });
		AddPointToLine({ 1,963, 2 });

		NewLine();
		AddPointToLine({ -4,983, 4 });
		AddPointToLine({ -8,1008,8 });
		AddPointToLine({ -9,1033,12 });
		AddPointToLine({ -7,1058,14 });
		AddPointToLine({ -3,1083,13 });
		AddPointToLine({ 0,1108,10 });
		AddPointToLine({ 3,1133, 6 });
		AddPointToLine({ 5,1158, 2 });
		AddPointToLine({ 5,1183,-1 });
		AddPointToLine({ 3,1208,-4 });


		// ============================================================
		// Л5
		// ============================================================

		NewLine();
		AddPointToLine({ -5,738, 0 });
		AddPointToLine({ -4,763, 3 });
		AddPointToLine({ -2,788, 5 });
		AddPointToLine({ 1,813, 5 });
		AddPointToLine({ 4,838, 3 });
		AddPointToLine({ 5,863,-1 });
		AddPointToLine({ 3,888,-4 });
		AddPointToLine({ -1,913,-5 });
		AddPointToLine({ -4,938,-3 });
		AddPointToLine({ -5,963, 1 });

		NewLine();
		AddPointToLine({ -3,983, 4 });
		AddPointToLine({ 0,1008,5 });
		AddPointToLine({ 3,1033,4 });
		AddPointToLine({ 5,1058,2 });
		AddPointToLine({ 5,1083,-1 });
		AddPointToLine({ 3,1108,-4 });
		AddPointToLine({ -1,1133,-5 });
		AddPointToLine({ -4,1158,-3 });
		AddPointToLine({ -5,1183, 1 });
		AddPointToLine({ -3,1208, 4 });


		// ============================================================
		// УЧАСТОК 2
		// Перенесён к концу участка 1
		// Основное направление теперь продолжается от Y ≈ 1208
		// ============================================================


		// ============================================================
		// Л1 — 0°
		// ============================================================

		NewLine();
		AddPointToLine({ 10,  1243, 19 });
		AddPointToLine({ 17, 1242, 19 });
		AddPointToLine({ 25, 1240, 19 });
		AddPointToLine({ 33, 1237, 19 });
		AddPointToLine({ 41, 1233, 19 });
		AddPointToLine({ 48, 1228, 19 });
		AddPointToLine({ 54, 1222, 19 });
		AddPointToLine({ 58, 1215, 19 });
		AddPointToLine({ 60, 1208, 19 });

		NewLine();
		AddPointToLine({ 30, 1208, 19 });
		AddPointToLine({ 84, 1210, 23 });
		AddPointToLine({ 100, 1209, 25 });
		AddPointToLine({ 115, 1207, 22 });
		AddPointToLine({ 130, 1209, 18 });
		AddPointToLine({ 142, 1208, 17 });

		NewLine();
		AddPointToLine({ 148, 1208, 19 });
		AddPointToLine({ 162, 1206, 15 });
		AddPointToLine({ 178, 1207, 13 });
		AddPointToLine({ 194, 1210, 16 });
		AddPointToLine({ 209, 1209, 21 });
		AddPointToLine({ 223, 1207, 23 });

		NewLine();
		AddPointToLine({ 230, 1208, 22 });
		AddPointToLine({ 245, 1210, 25 });
		AddPointToLine({ 261, 1211, 26 });
		AddPointToLine({ 277, 1209, 23 });
		AddPointToLine({ 293, 1206, 18 });
		AddPointToLine({ 307, 1208, 15 });

		NewLine();
		AddPointToLine({ 314, 1209, 17 });
		AddPointToLine({ 330, 1211, 14 });
		AddPointToLine({ 346, 1210, 12 });
		AddPointToLine({ 362, 1208, 15 });
		AddPointToLine({ 379, 1206, 20 });
		AddPointToLine({ 396, 1209, 23 });
		AddPointToLine({ 413, 1208, 21 });


		// ============================================================
		// Л2 — 90°
		// ============================================================

		NewLine();
		AddPointToLine({ 2, 1243, 35 });
		AddPointToLine({ 8, 1242, 35 });
		AddPointToLine({ 15,1240, 35 });
		AddPointToLine({ 22,1237, 35 });
		AddPointToLine({ 29,1233, 35 });
		AddPointToLine({ 36,1228, 35 });
		AddPointToLine({ 42,1222, 35 });
		AddPointToLine({ 46,1215, 35 });
		AddPointToLine({ 48,1208, 35 });

		NewLine();
		AddPointToLine({ 49,1209,35 });
		AddPointToLine({ 72,1211,31 });
		AddPointToLine({ 88,1210,29 });
		AddPointToLine({ 104,1208,32 });
		AddPointToLine({ 120,1206,37 });
		AddPointToLine({ 134,1209,39 });

		NewLine();
		AddPointToLine({ 140,1209,37 });
		AddPointToLine({ 155,1207,33 });
		AddPointToLine({ 171,1208,30 });
		AddPointToLine({ 187,1210,33 });
		AddPointToLine({ 203,1209,38 });
		AddPointToLine({ 218,1207,40 });

		NewLine();
		AddPointToLine({ 225,1208,37 });
		AddPointToLine({ 240,1210,32 });
		AddPointToLine({ 256,1211,29 });
		AddPointToLine({ 272,1209,32 });
		AddPointToLine({ 288,1206,37 });
		AddPointToLine({ 304,1208,40 });

		NewLine();
		AddPointToLine({ 311,1209,37 });
		AddPointToLine({ 327,1211,33 });
		AddPointToLine({ 343,1210,30 });
		AddPointToLine({ 359,1208,33 });
		AddPointToLine({ 375,1206,38 });
		AddPointToLine({ 392,1209,40 });
		AddPointToLine({ 409,1208,37 });


		// ============================================================
		// Л3 — 180°
		// ============================================================

		NewLine();
		AddPointToLine({ -13,1243,19 });
		AddPointToLine({ -7,1242,19 });
		AddPointToLine({ 0,1240,19 });
		AddPointToLine({ 7,1237,19 });
		AddPointToLine({ 14,1233,19 });
		AddPointToLine({ 21,1228,19 });
		AddPointToLine({ 27,1222,19 });
		AddPointToLine({ 31,1215,19 });
		AddPointToLine({ 33,1208,19 });

		NewLine();
		AddPointToLine({ 43,1208,19 });
		AddPointToLine({ 57,1210,15 });
		AddPointToLine({ 73,1209,12 });
		AddPointToLine({ 89,1207,15 });
		AddPointToLine({ 105,1209,20 });
		AddPointToLine({ 119,1208,23 });

		NewLine();
		AddPointToLine({ 126,1208,21 });
		AddPointToLine({ 141,1206,25 });
		AddPointToLine({ 157,1207,27 });
		AddPointToLine({ 173,1209,24 });
		AddPointToLine({ 189,1210,18 });
		AddPointToLine({ 204,1208,15 });

		NewLine();
		AddPointToLine({ 211,1209,17 });
		AddPointToLine({ 226,1211,22 });
		AddPointToLine({ 242,1210,26 });
		AddPointToLine({ 258,1208,24 });
		AddPointToLine({ 274,1206,18 });
		AddPointToLine({ 290,1208,14 });

		NewLine();
		AddPointToLine({ 297,1209,16 });
		AddPointToLine({ 313,1211,12 });
		AddPointToLine({ 329,1210,10 });
		AddPointToLine({ 345,1208,14 });
		AddPointToLine({ 361,1206,20 });
		AddPointToLine({ 377,1208,24 });
		AddPointToLine({ 394,1209,21 });


		// ============================================================
		// Л4 — 270°
		// ============================================================

		NewLine();
		AddPointToLine({ 2,1243,3 });
		AddPointToLine({ 8,1242,3 });
		AddPointToLine({ 15,1240,3 });
		AddPointToLine({ 22,1237,3 });
		AddPointToLine({ 29,1233,3 });
		AddPointToLine({ 36,1228,3 });
		AddPointToLine({ 42,1222,3 });
		AddPointToLine({ 46,1215,3 });
		AddPointToLine({ 48,1208,3 });

		NewLine();
		AddPointToLine({ 46,1209,3 });
		AddPointToLine({ 72,1211,7 });
		AddPointToLine({ 88,1210,9 });
		AddPointToLine({ 104,1208,6 });
		AddPointToLine({ 120,1206,1 });
		AddPointToLine({ 134,1209,-1 });

		NewLine();
		AddPointToLine({ 140,1209,1 });
		AddPointToLine({ 155,1207,5 });
		AddPointToLine({ 171,1208,8 });
		AddPointToLine({ 187,1210,5 });
		AddPointToLine({ 203,1209,0 });
		AddPointToLine({ 218,1207,-3 });

		NewLine();
		AddPointToLine({ 225,1208,1 });
		AddPointToLine({ 240,1210,6 });
		AddPointToLine({ 256,1211,9 });
		AddPointToLine({ 272,1209,5 });
		AddPointToLine({ 288,1206,0 });
		AddPointToLine({ 304,1208,-3 });

		NewLine();
		AddPointToLine({ 311,1209,1 });
		AddPointToLine({ 327,1211,5 });
		AddPointToLine({ 343,1210,8 });
		AddPointToLine({ 359,1208,5 });
		AddPointToLine({ 375,1206,0 });
		AddPointToLine({ 392,1209,-3 });
		AddPointToLine({ 409,1208,0 });


		// ============================================================
		// УЧАСТОК 3
		// Начало после участка 2
		// ============================================================


		// ============================================================
		// ЛИНИЯ 1
		// ============================================================

		NewLine();
		AddPointToLine({ 413, 1208,  19 });
		AddPointToLine({ 420, 1208,   2 });
		AddPointToLine({ 439, 1208, -10 });
		AddPointToLine({ 506, 1208, -34 });
		AddPointToLine({ 567, 1208,  18 });

		NewLine();
		AddPointToLine({ 413, 1208,  19 });
		AddPointToLine({ 431, 1206,  31 });
		AddPointToLine({ 445, 1203,  44 });
		AddPointToLine({ 443, 1204,  57 });
		AddPointToLine({ 438, 1207,  69 });
		AddPointToLine({ 423, 1210,  82 });
		AddPointToLine({ 398, 1212,  94 });
		AddPointToLine({ 389, 1211, 109 });
		AddPointToLine({ 393, 1205, 124 });

		NewLine();
		AddPointToLine({ 388, 1211, 119 });
		AddPointToLine({ 393, 1207, 134 });
		AddPointToLine({ 413, 1202, 149 });
		AddPointToLine({ 433, 1204, 164 });
		AddPointToLine({ 443, 1211, 179 });
		AddPointToLine({ 428, 1214, 194 });
		AddPointToLine({ 401, 1213, 209 });
		AddPointToLine({ 391, 1208, 222 });
		AddPointToLine({ 395, 1202, 236 });

		NewLine();
		AddPointToLine({ 385, 1207, 226 });
		AddPointToLine({ 395, 1204, 241 });
		AddPointToLine({ 423, 1201, 256 });
		AddPointToLine({ 440, 1205, 271 });
		AddPointToLine({ 438, 1211, 286 });
		AddPointToLine({ 418, 1214, 301 });
		AddPointToLine({ 388, 1212, 316 });
		AddPointToLine({ 385, 1208, 329 });
		AddPointToLine({ 403, 1202, 341 });

		NewLine();
		AddPointToLine({ 383, 1206, 331 });
		AddPointToLine({ 395, 1203, 346 });
		AddPointToLine({ 431, 1202, 361 });
		AddPointToLine({ 443, 1208, 376 });
		AddPointToLine({ 428, 1214, 391 });
		AddPointToLine({ 398, 1214, 406 });
		AddPointToLine({ 383, 1209, 421 });
		AddPointToLine({ 388, 1205, 434 });
		AddPointToLine({ 423, 1201, 446 });

		NewLine();
		AddPointToLine({ 401, 1203, 437 });
		AddPointToLine({ 429, 1201, 452 });
		AddPointToLine({ 449, 1204, 467 });
		AddPointToLine({ 446, 1210, 482 });
		AddPointToLine({ 421, 1215, 497 });
		AddPointToLine({ 396, 1212, 512 });
		AddPointToLine({ 391, 1206, 527 });
		AddPointToLine({ 401, 1203, 540 });
		AddPointToLine({ 411, 1202, 552 });

		NewLine();
		AddPointToLine({ 411, 1202, 542 });
		AddPointToLine({ 429, 1203, 557 });
		AddPointToLine({ 451, 1208, 572 });
		AddPointToLine({ 441, 1213, 587 });
		AddPointToLine({ 406, 1213, 602 });
		AddPointToLine({ 409, 1209, 615 });
		AddPointToLine({ 421, 1203, 627 });


		// ============================================================
		// ЛИНИЯ 2
		// ============================================================

		NewLine();
		AddPointToLine({ 413,1208,19 });
		AddPointToLine({ 395,1210,34 });
		AddPointToLine({ 383,1213,49 });
		AddPointToLine({ 391,1214,64 });
		AddPointToLine({ 418,1211,79 });
		AddPointToLine({ 435,1207,94 });
		AddPointToLine({ 435,1203,109 });
		AddPointToLine({ 423,1202,121 });
		AddPointToLine({ 413,1203,129 });

		NewLine();
		AddPointToLine({ 435,1203,119 });
		AddPointToLine({ 418,1203,134 });
		AddPointToLine({ 391,1206,149 });
		AddPointToLine({ 383,1211,164 });
		AddPointToLine({ 398,1214,179 });
		AddPointToLine({ 425,1213,194 });
		AddPointToLine({ 443,1208,209 });
		AddPointToLine({ 438,1204,222 });
		AddPointToLine({ 423,1203,234 });

		NewLine();
		AddPointToLine({ 398,1202,224 });
		AddPointToLine({ 388,1203,239 });
		AddPointToLine({ 383,1206,254 });
		AddPointToLine({ 393,1211,269 });
		AddPointToLine({ 423,1215,284 });
		AddPointToLine({ 441,1211,299 });
		AddPointToLine({ 435,1203,314 });
		AddPointToLine({ 418,1201,327 });
		AddPointToLine({ 408,1201,339 });

		NewLine();
		AddPointToLine({ 385,1205,329 });
		AddPointToLine({ 383,1208,344 });
		AddPointToLine({ 388,1211,359 });
		AddPointToLine({ 413,1215,374 });
		AddPointToLine({ 438,1212,389 });
		AddPointToLine({ 443,1206,404 });
		AddPointToLine({ 423,1202,419 });
		AddPointToLine({ 403,1202,432 });
		AddPointToLine({ 393,1203,444 });

		NewLine();
		AddPointToLine({ 383,1209,434 });
		AddPointToLine({ 388,1213,449 });
		AddPointToLine({ 398,1214,464 });
		AddPointToLine({ 418,1212,479 });
		AddPointToLine({ 443,1208,494 });
		AddPointToLine({ 431,1203,509 });
		AddPointToLine({ 401,1202,524 });
		AddPointToLine({ 388,1204,537 });
		AddPointToLine({ 383,1207,549 });

		NewLine();
		AddPointToLine({ 383,1207,539 });
		AddPointToLine({ 398,1211,554 });
		AddPointToLine({ 423,1215,569 });
		AddPointToLine({ 443,1212,584 });
		AddPointToLine({ 448,1207,599 });
		AddPointToLine({ 433,1203,609 });
		AddPointToLine({ 413,1203,619 });


		// ============================================================
		// ЛИНИЯ 3
		// ============================================================

		NewLine();
		AddPointToLine({ 413,1208,19 });
		AddPointToLine({ 425,1213,35 });
		AddPointToLine({ 438,1213,51 });
		AddPointToLine({ 443,1209,67 });
		AddPointToLine({ 427,1205,84 });
		AddPointToLine({ 401,1203,101 });
		AddPointToLine({ 378,1206,114 });
		AddPointToLine({ 385,1209,126 });
		AddPointToLine({ 397,1212,135 });

		NewLine();
		AddPointToLine({ 384,1206,125 });
		AddPointToLine({ 397,1210,134 });
		AddPointToLine({ 422,1214,151 });
		AddPointToLine({ 441,1209,164 });
		AddPointToLine({ 444,1202,181 });
		AddPointToLine({ 419,1203,194 });
		AddPointToLine({ 391,1208,211 });
		AddPointToLine({ 382,1210,224 });
		AddPointToLine({ 406,1215,241 });

		NewLine();
		AddPointToLine({ 383,1212,231 });
		AddPointToLine({ 406,1214,239 });
		AddPointToLine({ 436,1211,256 });
		AddPointToLine({ 447,1203,269 });
		AddPointToLine({ 430,1201,286 });
		AddPointToLine({ 401,1206,299 });
		AddPointToLine({ 382,1213,316 });
		AddPointToLine({ 389,1216,327 });
		AddPointToLine({ 406,1212,341 });

		NewLine();
		AddPointToLine({ 383,1209,331 });
		AddPointToLine({ 410,1213,346 });
		AddPointToLine({ 443,1210,359 });
		AddPointToLine({ 430,1201,376 });
		AddPointToLine({ 401,1200,389 });
		AddPointToLine({ 383,1207,406 });
		AddPointToLine({ 399,1216,419 });
		AddPointToLine({ 427,1215,434 });
		AddPointToLine({ 433,1209,446 });

		NewLine();
		AddPointToLine({ 443,1207,437 });
		AddPointToLine({ 431,1201,452 });
		AddPointToLine({ 415,1200,465 });
		AddPointToLine({ 394,1207,482 });
		AddPointToLine({ 383,1214,495 });
		AddPointToLine({ 407,1217,512 });
		AddPointToLine({ 437,1212,525 });
		AddPointToLine({ 446,1205,540 });
		AddPointToLine({ 440,1203,552 });

		NewLine();
		AddPointToLine({ 423,1200,542 });
		AddPointToLine({ 409,1204,550 });
		AddPointToLine({ 390,1210,567 });
		AddPointToLine({ 382,1216,580 });
		AddPointToLine({ 403,1213,597 });
		AddPointToLine({ 426,1206,608 });
		AddPointToLine({ 413,1203,621 });

		// ============================================================
// ЛИНИЯ 2 — РАНДОМИЗИРОВАННАЯ
// ВТОРАЯ ШИРОКАЯ ЛИНИЯ ТРЕТЬЕГО УЧАСТКА
// Перенесено: X +417, Y +1208, Z +18
// Начало: { 567, 1208, 18 }
// ============================================================

// 2A
		NewLine();
		AddPointToLine({ 567, 1208,  18 });
		AddPointToLine({ 546, 1213,  32 });
		AddPointToLine({ 533, 1210,  47 });
		AddPointToLine({ 539, 1216,  62 });
		AddPointToLine({ 566, 1212,  79 });
		AddPointToLine({ 593, 1205,  92 });
		AddPointToLine({ 597, 1200, 107 });
		AddPointToLine({ 581, 1206, 121 });
		AddPointToLine({ 568, 1201, 129 });

		// 2B
		NewLine();
		AddPointToLine({ 588, 1204, 119 });
		AddPointToLine({ 573, 1200, 134 });
		AddPointToLine({ 549, 1207, 147 });
		AddPointToLine({ 533, 1214, 164 });
		AddPointToLine({ 546, 1217, 177 });
		AddPointToLine({ 575, 1211, 194 });
		AddPointToLine({ 600, 1206, 207 });
		AddPointToLine({ 596, 1201, 222 });
		AddPointToLine({ 523, 1206, 229 });

		// 2C
		NewLine();
		AddPointToLine({ 549, 1203, 224 });
		AddPointToLine({ 536, 1201, 239 });
		AddPointToLine({ 531, 1209, 252 });
		AddPointToLine({ 544, 1216, 269 });
		AddPointToLine({ 573, 1214, 282 });
		AddPointToLine({ 596, 1207, 299 });
		AddPointToLine({ 588, 1200, 312 });
		AddPointToLine({ 566, 1204, 327 });
		AddPointToLine({ 554, 1202, 339 });


		// ============================================================
		// ЦЕНТРАЛЬНАЯ СПИРАЛЬНАЯ ВОРОНКА
		// ПОДКЛЮЧЕНИЕ К 2C
		// ============================================================

		// Вход 1
		NewLine();
		AddPointToLine({ 544, 1216, 269 });
		AddPointToLine({ 537, 1215, 276 });
		AddPointToLine({ 535, 1214, 284 });
		AddPointToLine({ 537, 1213, 292 });
		AddPointToLine({ 545, 1213, 298 });
		AddPointToLine({ 555, 1213, 302 });

		// Вход 2
		NewLine();
		AddPointToLine({ 573, 1214, 282 });
		AddPointToLine({ 567, 1215, 288 });
		AddPointToLine({ 562, 1214, 294 });
		AddPointToLine({ 559, 1213, 298 });
		AddPointToLine({ 555, 1213, 302 });

		// Вход 3
		NewLine();
		AddPointToLine({ 596, 1207, 299 });
		AddPointToLine({ 587, 1208, 301 });
		AddPointToLine({ 577, 1210, 302 });
		AddPointToLine({ 567, 1212, 302 });
		AddPointToLine({ 555, 1213, 302 });


		// ============================================================
		// СПИРАЛЬНАЯ ВОРОНКА — НИТЬ 1
		// ============================================================

		NewLine();
		AddPointToLine({ 555, 1213, 302 });
		AddPointToLine({ 572, 1211, 306 });
		AddPointToLine({ 587, 1208, 316 });
		AddPointToLine({ 598, 1203, 331 });
		AddPointToLine({ 601, 1197, 348 });
		AddPointToLine({ 596, 1191, 365 });
		AddPointToLine({ 583, 1185, 378 });
		AddPointToLine({ 567, 1179, 384 });
		AddPointToLine({ 551, 1173, 380 });
		AddPointToLine({ 538, 1167, 368 });
		AddPointToLine({ 532, 1161, 352 });
		AddPointToLine({ 534, 1155, 335 });
		AddPointToLine({ 544, 1149, 322 });
		AddPointToLine({ 558, 1143, 315 });
		AddPointToLine({ 573, 1137, 317 });
		AddPointToLine({ 584, 1131, 328 });
		AddPointToLine({ 589, 1125, 343 });
		AddPointToLine({ 585, 1119, 358 });
		AddPointToLine({ 574, 1113, 368 });
		AddPointToLine({ 560, 1107, 370 });
		AddPointToLine({ 549, 1101, 362 });
		AddPointToLine({ 543, 1095, 349 });
		AddPointToLine({ 545, 1089, 336 });
		AddPointToLine({ 554, 1083, 328 });
		AddPointToLine({ 565, 1077, 329 });
		AddPointToLine({ 574, 1071, 337 });
		AddPointToLine({ 577, 1065, 348 });
		AddPointToLine({ 572, 1059, 357 });
		AddPointToLine({ 563, 1053, 360 });
		AddPointToLine({ 556, 1047, 355 });
		AddPointToLine({ 554, 1041, 346 });
		AddPointToLine({ 560, 1035, 339 });
		AddPointToLine({ 567, 1028, 338 });


		// ============================================================
		// СПИРАЛЬНАЯ ВОРОНКА — НИТЬ 2
		// ============================================================

		NewLine();
		AddPointToLine({ 555, 1213, 302 });
		AddPointToLine({ 545, 1212, 316 });
		AddPointToLine({ 540, 1209, 333 });
		AddPointToLine({ 543, 1204, 351 });
		AddPointToLine({ 554, 1198, 365 });
		AddPointToLine({ 569, 1192, 374 });
		AddPointToLine({ 586, 1186, 372 });
		AddPointToLine({ 598, 1180, 360 });
		AddPointToLine({ 601, 1174, 343 });
		AddPointToLine({ 596, 1168, 327 });
		AddPointToLine({ 583, 1162, 316 });
		AddPointToLine({ 568, 1156, 314 });
		AddPointToLine({ 554, 1150, 322 });
		AddPointToLine({ 547, 1144, 335 });
		AddPointToLine({ 549, 1138, 349 });
		AddPointToLine({ 559, 1132, 358 });
		AddPointToLine({ 572, 1126, 359 });
		AddPointToLine({ 582, 1120, 351 });
		AddPointToLine({ 586, 1114, 339 });
		AddPointToLine({ 581, 1108, 329 });
		AddPointToLine({ 571, 1102, 325 });
		AddPointToLine({ 560, 1096, 330 });
		AddPointToLine({ 554, 1090, 340 });
		AddPointToLine({ 557, 1084, 350 });
		AddPointToLine({ 566, 1078, 355 });
		AddPointToLine({ 574, 1072, 350 });
		AddPointToLine({ 577, 1066, 341 });
		AddPointToLine({ 572, 1060, 334 });
		AddPointToLine({ 565, 1054, 333 });
		AddPointToLine({ 559, 1048, 338 });
		AddPointToLine({ 558, 1042, 345 });
		AddPointToLine({ 563, 1036, 349 });
		AddPointToLine({ 567, 1030, 346 });


		// ============================================================
		// СПИРАЛЬНАЯ ВОРОНКА — НИТЬ 3
		// ============================================================

		NewLine();
		AddPointToLine({ 555, 1213, 302 });
		AddPointToLine({ 549, 1211, 318 });
		AddPointToLine({ 553, 1208, 335 });
		AddPointToLine({ 564, 1203, 349 });
		AddPointToLine({ 579, 1197, 355 });
		AddPointToLine({ 592, 1191, 350 });
		AddPointToLine({ 598, 1185, 337 });
		AddPointToLine({ 595, 1179, 322 });
		AddPointToLine({ 583, 1173, 312 });
		AddPointToLine({ 568, 1167, 310 });
		AddPointToLine({ 554, 1161, 317 });
		AddPointToLine({ 546, 1155, 330 });
		AddPointToLine({ 547, 1149, 344 });
		AddPointToLine({ 557, 1143, 353 });
		AddPointToLine({ 570, 1137, 354 });
		AddPointToLine({ 581, 1131, 346 });
		AddPointToLine({ 585, 1125, 335 });
		AddPointToLine({ 580, 1119, 325 });
		AddPointToLine({ 570, 1113, 320 });
		AddPointToLine({ 560, 1107, 324 });
		AddPointToLine({ 554, 1101, 334 });
		AddPointToLine({ 556, 1095, 344 });
		AddPointToLine({ 565, 1089, 350 });
		AddPointToLine({ 574, 1083, 347 });
		AddPointToLine({ 578, 1077, 338 });
		AddPointToLine({ 574, 1071, 331 });
		AddPointToLine({ 566, 1065, 329 });
		AddPointToLine({ 560, 1059, 334 });
		AddPointToLine({ 559, 1053, 341 });
		AddPointToLine({ 564, 1047, 346 });
		AddPointToLine({ 570, 1041, 345 });
		AddPointToLine({ 573, 1035, 340 });
		AddPointToLine({ 567, 1030, 338 });


		// ============================================================
		// ПРОДОЛЖЕНИЕ ВТОРОЙ ШИРОКОЙ ЛИНИИ
		// ============================================================

		// 2D
		NewLine();
		AddPointToLine({ 539, 1206, 327 });
		AddPointToLine({ 534, 1212, 342 });
		AddPointToLine({ 548, 1216, 359 });
		AddPointToLine({ 574, 1213, 372 });
		AddPointToLine({ 598, 1207, 389 });
		AddPointToLine({ 594, 1201, 402 });
		AddPointToLine({ 574, 1200, 419 });
		AddPointToLine({ 555, 1206, 430 });
		AddPointToLine({ 546, 1213, 444 });

		// 2E
		NewLine();
		AddPointToLine({ 548, 1210, 434 });
		AddPointToLine({ 548, 1216, 447 });
		AddPointToLine({ 561, 1213, 464 });
		AddPointToLine({ 583, 1209, 477 });
		AddPointToLine({ 600, 1204, 494 });
		AddPointToLine({ 588, 1200, 507 });
		AddPointToLine({ 561, 1205, 524 });
		AddPointToLine({ 538, 1202, 537 });
		AddPointToLine({ 547, 1204, 549 });

		// 2F
		NewLine();
		AddPointToLine({ 541, 1207, 539 });
		AddPointToLine({ 556, 1214, 552 });
		AddPointToLine({ 580, 1216, 569 });
		AddPointToLine({ 598, 1209, 582 });
		AddPointToLine({ 593, 1202, 599 });
		AddPointToLine({ 576, 1201, 609 });
		AddPointToLine({ 567, 1203, 618 });

#endif

		//#define Tisha
#ifdef Tisha
		// СОЗВЕЗДИЕ БЛИЗНЕЦЫ
		//
		// Плоскость рисунка: X-Z
		// X = горизонталь
		// Z = вертикаль
		// Y = глубина
		//
		// Скорость: 500 ед/сек
		//
		// 1-14 = 2 минуты = 60000 единиц
		//
		// Длины участков:
		// 1-14  =  60000
		// 9-14  =  75000
		// 14-8  = 195000
		// 8-10  = 180000
		// 10-7  = 240000
		// 8-13  = 120000
		// 13-3  = 195000
		// 14-12 =  60000
		// 12-17 = 135000
		// 2-17  = 135000
		// 17-11 = 195000
		// 17-5  = 300000
		// 5-15  = 195000
		// 5-4   = 225000
		// 4-6   =  60000
		// 6-16  =  75000
		//============================================================



		//============================================================
		// ЛИНИИ
		//
		// Каждая линия точно начинается и заканчивается в координатах
		// соответствующих звёзд.
		//
		// 7 точек на каждый участок.
		// X = горизонталь рисунка
		// Z = вертикаль рисунка
		// Y = глубина
		//============================================================


		//============================================================
		// ЛИНИИ — МАСШТАБ x4 ОТНОСИТЕЛЬНО ЗВЕЗДЫ 1
		//============================================================


		//====================
		// 1 -> 14
		//====================
		NewLine();
		AddPointToLine({ 10000, 30065, 50000 });
		AddPointToLine({ 21212, -3527, 30944 });
		AddPointToLine({ 32420, -36863, 11884 });
		AddPointToLine({ 43632, -70195, -7176 });
		AddPointToLine({ 54844, -103527, -26232 });
		AddPointToLine({ 66052, -136863, -45288 });
		AddPointToLine({ 77264, -170195, -64348 });


		//====================
// 14 -> 9
// Прямая линия
//====================
		NewLine();
		AddPointToLine({ 77264, -170195, -64348 });
		AddPointToLine({ 54690, -133528, -89615 });
		AddPointToLine({ 32116,  -96861,-114882 });
		AddPointToLine({ 9542,  -60195,-140149 });
		AddPointToLine({ -13032, -23528,-165416 });
		AddPointToLine({ -35606,  13139,-190684 });
		AddPointToLine({ -59180,  49805,-215952 });



		//====================
		// 14 -> 8
		//====================
		NewLine();
		AddPointToLine({ 77264, -170195, -64348 });
		AddPointToLine({ 122328, -123527, -177004 });
		AddPointToLine({ 167388, -76863, -289660 });
		AddPointToLine({ 212452, -30195, -402320 });
		AddPointToLine({ 257516, 16473, -514976 });
		AddPointToLine({ 302576, 63137, -627632 });
		AddPointToLine({ 347640, 109805, -740288 });


		//====================
		// 8 -> 10
		//====================
		NewLine();
		AddPointToLine({ 347640, 109805, -740288 });
		AddPointToLine({ 347640, 43137, -840064 });
		AddPointToLine({ 347640, -23527, -939844 });
		AddPointToLine({ 347640, -90195, -1039624 });
		AddPointToLine({ 347640, -156863, -1139400 });
		AddPointToLine({ 347640, -223527, -1239176 });
		AddPointToLine({ 347640, -290195, -1338956 });


		//====================
		// 10 -> 7
		//====================
		NewLine();
		AddPointToLine({ 347640, -290195, -1338956 });
		AddPointToLine({ 461216, -223527, -1429816 });
		AddPointToLine({ 574796, -156863, -1520680 });
		AddPointToLine({ 688372, -90195, -1611540 });
		AddPointToLine({ 801948, -23527, -1702400 });
		AddPointToLine({ 915528, 43137, -1793264 });
		AddPointToLine({ 1029104, 109805, -1884124 });


		//====================
		// 8 -> 13
		//====================
		NewLine();
		AddPointToLine({ 347640, 109805, -740288 });
		AddPointToLine({ 399888, 56473, -769024 });
		AddPointToLine({ 452136, 3137, -797760 });
		AddPointToLine({ 504384, -50195, -826496 });
		AddPointToLine({ 556628, -103527, -855236 });
		AddPointToLine({ 608876, -156863, -883972 });
		AddPointToLine({ 661124, -210195, -912708 });


		//====================
		// 13 -> 3
		//====================
		NewLine();
		AddPointToLine({ 661124, -210195, -912708 });
		AddPointToLine({ 760528, -156863, -977320 });
		AddPointToLine({ 859928, -103527, -1041932 });
		AddPointToLine({ 959332, -50195, -1106544 });
		AddPointToLine({ 1058736, 3137, -1171152 });
		AddPointToLine({ 1158136, 56473, -1235764 });
		AddPointToLine({ 1257540, 109805, -1300376 });


		//====================
		// 14 -> 12
		//====================
		NewLine();
		AddPointToLine({ 77264, -170195, -64348 });
		AddPointToLine({ 97040, -136863, -54460 });
		AddPointToLine({ 116816, -103527, -44572 });
		AddPointToLine({ 136592, -70195, -34684 });
		AddPointToLine({ 156372, -36863, -24796 });
		AddPointToLine({ 176148, -3527, -14908 });
		AddPointToLine({ 195924, 29805, -5020 });


		//====================
		// 12 -> 17
		//====================
		NewLine();
		AddPointToLine({ 195924, 29805, -5020 });
		AddPointToLine({ 243600, -43527, 16172 });
		AddPointToLine({ 291280, -116863, 37360 });
		AddPointToLine({ 338960, -190195, 58552 });
		AddPointToLine({ 386636, -263527, 79744 });
		AddPointToLine({ 434312, -336863, 100932 });
		AddPointToLine({ 481992, -410195, 122124 });


		//====================
		// 2 -> 17
		//====================
		NewLine();
		AddPointToLine({ 190000, 109805, 310000 });
		AddPointToLine({ 238664, 23137, 286020 });
		AddPointToLine({ 287328, -63527, 262040 });
		AddPointToLine({ 335996, -150195, 238064 });
		AddPointToLine({ 384660, -236863, 214084 });
		AddPointToLine({ 433324, -323527, 190104 });
		AddPointToLine({ 481992, -410195, 122124 });


		//====================
		// 17 -> 11
		//====================
		NewLine();
		AddPointToLine({ 481992, -410195, 122124 });
		AddPointToLine({ 567404, -316863, 152016 });
		AddPointToLine({ 652816, -223527, 181912 });
		AddPointToLine({ 738228, -130195, 211808 });
		AddPointToLine({ 823640, -36863, 241700 });
		AddPointToLine({ 909052, 56473, 271592 });
		AddPointToLine({ 994464, 149805, 301488 });


		//====================
		// 17 -> 5
		//====================
		NewLine();
		AddPointToLine({ 481992, -410195, 122124 });
		AddPointToLine({ 539992, -290195, 36572 });
		AddPointToLine({ 597996, -170195, -48976 });
		AddPointToLine({ 655996, -50195, -134528 });
		AddPointToLine({ 713996, 69805, -219680 });
		AddPointToLine({ 772000, 189805, -305628 });
		AddPointToLine({ 830000, 309805, -390000 });


		//====================
		// 5 -> 15
		//====================
		NewLine();
		AddPointToLine({ 830000, 309805, -390000 });
		AddPointToLine({ 955328, 189805, -543332 });
		AddPointToLine({ 1080652, 69805, -696668 });
		AddPointToLine({ 1205980, -50195, -850000 });
		AddPointToLine({ 1331308, -170195, -1003332 });
		AddPointToLine({ 1456632, -290195, -1156668 });
		AddPointToLine({ 1581960, -410195, -1310000 });


		//====================
// 5 -> 4
//====================
		NewLine();
		AddPointToLine({ 830000, 309805, -390000 });
		AddPointToLine({ 915668, 233137, -410000 });
		AddPointToLine({ 1001332, 156473, -440000 });
		AddPointToLine({ 1087000, 79805, -480000 });
		AddPointToLine({ 1172668, 3137, -530000 });
		AddPointToLine({ 1278332, -73527, -610000 });
		AddPointToLine({ 1370000, -150195, -700000 });


		//====================
		// 4 -> 6
		//====================
		NewLine();
		AddPointToLine({ 1370000, -150195, -700000 });
		AddPointToLine({ 1376668, -130195, -680000 });
		AddPointToLine({ 1383332, -110195, -650000 });
		AddPointToLine({ 1390000, -90195, -630000 });
		AddPointToLine({ 1396668, -70195, -610000 });
		AddPointToLine({ 1403332, -50195, -600000 });
		AddPointToLine({ 1410000, -30195, -590000 });


		//====================
		// 6 -> 16
		//====================
		NewLine();
		AddPointToLine({ 1410000, -30195, -590000 });
		AddPointToLine({ 1476668, -60195, -570000 });
		AddPointToLine({ 1543332, -90195, -550000 });
		AddPointToLine({ 1610000, -120195, -530000 });
		AddPointToLine({ 1676668, -150195, -510000 });
		AddPointToLine({ 1743332, -180195, -495000 });
		AddPointToLine({ 1670000, -210195, -490000 });


		//============================================================
		// ЗВЁЗДЫ — МАСШТАБ x4 ОТНОСИТЕЛЬНО ЗВЕЗДЫ 1
		//============================================================


		// 1
		NewStar({
			.x = 10000,
			.y = 30065,
			.z = 50000,
			.rad = 6630,
			.r = 100,
			.g = 0,
			.b = 0,
			.brightness = 100
			});


		// 2
		NewStar({
			.x = 190000,
			.y = 109805,
			.z = 310000,
			.rad = 6630,
			.r = 100,
			.g = 0,
			.b = 0,
			.brightness = 100
			});


		// 3
		NewStar({
			.x = 1257540,
			.y = 109805,
			.z = -1300376,
			.rad = 6630,
			.r = 100,
			.g = 0,
			.b = 0,
			.brightness = 100
			});


		// 4
		NewStar({
			.x = 1370000,
			.y = -150195,
			.z = -700000,
			.rad = 6630,
			.r = 100,
			.g = 100,
			.b = 0,
			.brightness = 100
			});


		// 5
		NewStar({
			.x = 830000,
			.y = 309805,
			.z = -390000,
			.rad = 6630,
			.r = 0,
			.g = 100,
			.b = 0,
			.brightness = 100
			});


		// 6
		NewStar({
			.x = 1410000,
			.y = -30195,
			.z = -590000,
			.rad = 6630,
			.r = 100,
			.g = 100,
			.b = 0,
			.brightness = 100
			});


		// 7
		NewStar({
			.x = 1029104,
			.y = 109805,
			.z = -1884124,
			.rad = 6630,
			.r = 100,
			.g = 0,
			.b = 0,
			.brightness = 100
			});


		// 8
		NewStar({
			.x = 347640,
			.y = 109805,
			.z = -740288,
			.rad = 6630,
			.r = 0,
			.g = 100,
			.b = 0,
			.brightness = 100
			});


		// 9
		NewStar({
			.x = -59180,
			.y = 49805,
			.z = -215952,
			.rad = 6630,
			.r = 100,
			.g = 0,
			.b = 0,
			.brightness = 100
			});


		// 10
		NewStar({
			.x = 347640,
			.y = -290195,
			.z = -1338956,
			.rad = 6630,
			.r = 100,
			.g = 100,
			.b = 0,
			.brightness = 100
			});


		// 11
		NewStar({
			.x = 994464,
			.y = 149805,
			.z = 301488,
			.rad = 6630,
			.r = 100,
			.g = 0,
			.b = 0,
			.brightness = 100
			});


		// 12
		NewStar({
			.x = 195924,
			.y = 29805,
			.z = -5020,
			.rad = 6630,
			.r = 0,
			.g = 0,
			.b = 100,
			.brightness = 100
			});


		// 13
		NewStar({
			.x = 661124,
			.y = -210195,
			.z = -912708,
			.rad = 6630,
			.r = 100,
			.g = 100,
			.b = 0,
			.brightness = 100
			});


		// 14
		NewStar({
			.x = 77264,
			.y = -170195,
			.z = -64348,
			.rad = 6630,
			.r = 0,
			.g = 0,
			.b = 100,
			.brightness = 100
			});


		// 15
		NewStar({
			.x = 1581960,
			.y = -410195,
			.z = -1310000,
			.rad = 6630,
			.r = 100,
			.g = 0,
			.b = 0,
			.brightness = 100
			});


		// 16
		NewStar({
			.x = 1670000,
			.y = -210195,
			.z = -490000,
			.rad = 6630,
			.r = 100,
			.g = 0,
			.b = 0,
			.brightness = 100
			});


		// 17
		NewStar({
			.x = 481992,
			.y = -410195,
			.z = 122124,
			.rad = 6630,
			.r = 0,
			.g = 0,
			.b = 100,
			.brightness = 100
			});
#endif


#define Stepa
#ifdef Stepa


		//============================================================
// БЛИЗНЕЦЫ
//
// Масштаб относительно текущей версии:
// ещё ×1/500.
//
// Общий масштаб относительно исходной большой версии:
// ×1/2000.
//
// Центр: 0, 0, 0
// Все координаты — целые.
//============================================================


//====================
// 1 -> 14
//====================
		//NewLine();
		//AddPointToLine({ -740, 30, 800 });
		//AddPointToLine({ -729, -4, 781 });
		//AddPointToLine({ -718, -37, 762 });
		//AddPointToLine({ -706, -70, 743 });
		//AddPointToLine({ -695, -104, 724 });
		//AddPointToLine({ -684, -137, 705 });
		//AddPointToLine({ -673, -170, 686 });
		//
		//
		////====================
		//// 14 -> 9
		////====================
		//NewLine();
		//AddPointToLine({ -673, -170, 686 });
		//AddPointToLine({ -695, -134, 660 });
		//AddPointToLine({ -718, -97, 635 });
		//AddPointToLine({ -740, -60, 610 });
		//AddPointToLine({ -763, -24, 585 });
		//AddPointToLine({ -786, 13, 559 });
		//AddPointToLine({ -809, 50, 534 });
		//
		//
		////====================
		//// 14 -> 8
		////====================
		//NewLine();
		//AddPointToLine({ -673, -170, 686 });
		//AddPointToLine({ -628, -124, 573 });
		//AddPointToLine({ -583, -77, 460 });
		//AddPointToLine({ -538, -30, 348 });
		//AddPointToLine({ -492, 16, 235 });
		//AddPointToLine({ -447, 63, 122 });
		//AddPointToLine({ -402, 110, 10 });
		//
		//
		////====================
		//// 8 -> 10
		////====================
		//NewLine();
		//AddPointToLine({ -402, 110, 10 });
		//AddPointToLine({ -402, 43, -90 });
		//AddPointToLine({ -402, -24, -190 });
		//AddPointToLine({ -402, -90, -290 });
		//AddPointToLine({ -402, -157, -389 });
		//AddPointToLine({ -402, -224, -489 });
		//AddPointToLine({ -402, -290, -589 });
		//
		//
		////====================
		//// 10 -> 7
		////====================
		//NewLine();
		//AddPointToLine({ -402, -290, -589 });
		//AddPointToLine({ -289, -224, -680 });
		//AddPointToLine({ -175, -157, -771 });
		//AddPointToLine({ -62, -90, -862 });
		//AddPointToLine({ 52, -24, -952 });
		//AddPointToLine({ 166, 43, -1043 });
		//AddPointToLine({ 279, 110, -1134 });


		////====================
		//// 8 -> 13
		////====================Э
		////чистая линия
		//NewLine();
		//AddPointToLine({ -402, 110, 10 });
		//AddPointToLine({ -350, 56, -19 });
		//AddPointToLine({ -298, 3, -48 });
		//AddPointToLine({ -246, -50, -76 });
		//AddPointToLine({ -193, -104, -105 });
		//AddPointToLine({ -141, -157, -134 });
		//AddPointToLine({ -89, -210, -163 });

		//====================
		// 13 -> 3
		//====================
		// ============================================================
		// Входная трасса
		// ============================================================



		// ============================================================
		// Л1 — внешний правый элемент
		// ============================================================

		NewLine();
		AddPointToLine({ 507, 110, -550 });
		AddPointToLine({ 507, 92, -540 });
		AddPointToLine({ 506, 80, -535 });
		AddPointToLine({ 504, 66, -525 });
		AddPointToLine({ 497, 60, -508 });
		AddPointToLine({ 482, 72, -493 });
		AddPointToLine({ 476, 86, -488 });
		AddPointToLine({ 471, 102, -484 });
		AddPointToLine({ 458, 115, -476 });
		AddPointToLine({ 447, 122, -472 });
		AddPointToLine({ 436, 118, -470 });
		AddPointToLine({ 430, 96, -474 });
		AddPointToLine({ 426, 82, -478 });
		AddPointToLine({ 426, 94, -491 });
		AddPointToLine({ 425, 107, -505 });



		// Верхний зубец
		NewLine();
		AddPointToLine({ 478, 111, -481 });
		AddPointToLine({ 466, 117, -471 });
		AddPointToLine({ 457, 113, -467 });
		AddPointToLine({ 446, 103, -460 });
		AddPointToLine({ 438, 100, -458 });
		AddPointToLine({ 434, 100, -458 });
		AddPointToLine({ 429, 100, -460 });
		AddPointToLine({ 422, 101, -466 });
		AddPointToLine({ 419, 103, -472 });
		AddPointToLine({ 419, 105, -476 });
		AddPointToLine({ 422, 110, -486 });

		// Малая правая петля
		NewLine();
		AddPointToLine({ 494, 63, -500 });
		AddPointToLine({ 485, 71, -490 });
		AddPointToLine({ 484, 79, -485 });
		AddPointToLine({ 487, 87, -481 });
		AddPointToLine({ 495, 95, -485 });
		AddPointToLine({ 503, 102, -494 });
		AddPointToLine({ 505, 108, -496 });
		AddPointToLine({ 502, 114, -494 });
		AddPointToLine({ 485, 114, -485 });

		// ============================================================
		// Л1 — левая / вторая половина
		// ============================================================

		NewLine();
		AddPointToLine({ 425, 97, -500 });
		AddPointToLine({ 424, 111, -513 });
		AddPointToLine({ 421, 136, -519 });
		AddPointToLine({ 412, 145, -517 });
		AddPointToLine({ 399, 151, -513 });
		AddPointToLine({ 386, 152, -505 });
		AddPointToLine({ 381, 151, -501 });
		AddPointToLine({ 376, 149, -496 });
		AddPointToLine({ 364, 143, -481 });
		AddPointToLine({ 358, 132, -472 });
		AddPointToLine({ 353, 118, -464 });
		AddPointToLine({ 351, 96, -454 });
		AddPointToLine({ 346, 80, -449 });
		AddPointToLine({ 337, 69, -444 });
		AddPointToLine({ 327, 61, -439 });



		// Нижний зубец второй половины
		NewLine();
		AddPointToLine({ 387, 116, -508 });
		AddPointToLine({ 402, 118, -519 });
		AddPointToLine({ 408, 120, -524 });
		AddPointToLine({ 415, 121, -526 });
		AddPointToLine({ 423, 121, -526 });
		AddPointToLine({ 433, 119, -521 });
		AddPointToLine({ 442, 99, -501 });
		AddPointToLine({ 437, 92, -497 });

		// Малая левая петля
		NewLine();
		AddPointToLine({ 331, 102, -481 });
		AddPointToLine({ 365, 105, -487 });
		AddPointToLine({ 372, 104, -493 });
		AddPointToLine({ 372, 104, -499 });
		AddPointToLine({ 369, 104, -504 });
		AddPointToLine({ 363, 105, -508 });
		AddPointToLine({ 358, 109, -508 });
		AddPointToLine({ 354, 116, -502 });
		AddPointToLine({ 354, 120, -493 });
		AddPointToLine({ 364, 120, -488 });
		AddPointToLine({ 389, 114, -507 });

		// ============================================================
		// Л2 — внешний контур ландмарка
		// ============================================================

		// ============================================================
// ============================================================
// LANDMARK — ЗАМКНУТОЕ КОЛЬЦО + 2 КОНИЧЕСКИЕ СПИРАЛИ
//
// Центр основания кольца: { 265, 55, -465 }
// Вершина конуса:         { 265, 205, -465 }
//
// Структура:
// 1. Замкнутое горизонтальное кольцо
// 2. Первая спираль — идёт вверх по конусу
// 3. Вторая спираль — напротив первой, также идёт вверх
//
// Спирали делают 2.5 оборота и плавно сужаются к вершине.
// ============================================================


		const float Pi = 3.14159265359f;


		// ============================================================
		// 1. НИЖНЕЕ ЗАМКНУТОЕ КОЛЬЦО
		//
		// Кольцо лежит в плоскости XZ на Y = 55.
		// Первая и последняя точки совпадают — линия гарантированно
		// возвращается в точку старта и замыкается.
		// ============================================================

		NewLine();

		AddPointToLine({ 375, 55, -465 });
		AddPointToLine({ 373, 55, -444 });
		AddPointToLine({ 367, 55, -425 });
		AddPointToLine({ 357, 55, -406 });
		AddPointToLine({ 344, 55, -389 });
		AddPointToLine({ 328, 55, -376 });
		AddPointToLine({ 310, 55, -366 });
		AddPointToLine({ 289, 55, -359 });
		AddPointToLine({ 265, 55, -357 });
		AddPointToLine({ 242, 55, -359 });
		AddPointToLine({ 221, 55, -366 });
		AddPointToLine({ 202, 55, -376 });
		AddPointToLine({ 186, 55, -389 });
		AddPointToLine({ 173, 55, -406 });
		AddPointToLine({ 163, 55, -425 });
		AddPointToLine({ 157, 55, -444 });
		AddPointToLine({ 155, 55, -465 });
		AddPointToLine({ 157, 55, -486 });
		AddPointToLine({ 163, 55, -505 });
		AddPointToLine({ 173, 55, -524 });
		AddPointToLine({ 186, 55, -541 });
		AddPointToLine({ 202, 55, -554 });
		AddPointToLine({ 221, 55, -564 });
		AddPointToLine({ 242, 55, -571 });
		AddPointToLine({ 265, 55, -573 });
		AddPointToLine({ 289, 55, -571 });
		AddPointToLine({ 310, 55, -564 });
		AddPointToLine({ 328, 55, -554 });
		AddPointToLine({ 344, 55, -541 });
		AddPointToLine({ 357, 55, -524 });
		AddPointToLine({ 367, 55, -505 });
		AddPointToLine({ 373, 55, -486 });

		// Точное замыкание кольца: та же точка, что и первая.
		AddPointToLine({ 375, 55, -465 });


		// ============================================================
		// 2. ПЕРВАЯ КОНИЧЕСКАЯ СПИРАЛЬ
		//
		// Стартует на кольце справа: { 373, 57, -465 }
		// Поднимается вверх, делает 2.5 оборота,
		// сужается и приходит в вершину конуса.
		// ============================================================

		NewLine();

		int SpiralPointCount = 96;
		float BaseRadius = 78.0f;
		float TopRadius = 0.0f;
		float BaseY = 57.0f;
		float TopY = 405.0f;
		float Turns = 20.5f;

		for (int i = 0; i <= SpiralPointCount; ++i)
		{

			// Радиус плавно уменьшается к вершине.
			float t = (float)i / (float)SpiralPointCount;

			// 2.2f — степень сужения.
			// Чем значение больше 1.0f, тем быстрее спираль сужается при подъёме.
			float taper = pow(1.0f - t, 10.5f);

			float radius = TopRadius + (BaseRadius - TopRadius) * taper;
			int y = BaseY + (TopY - BaseY) * t;

			// 2.5 оборота вокруг вертикальной оси Y.
			float angle = t * Turns * 2.0f * Pi;

			int x = 265.0f + cos(angle) * radius;
			int z = -465.0f + sin(angle) * radius;

			AddPointToLine({ x, y, z });
		}


		// ============================================================
		// 3. ВТОРАЯ КОНИЧЕСКАЯ СПИРАЛЬ
		//
		// Начинается с противоположной стороны кольца:
		// { 157, 57, -465 }
		//
		// Эта спираль смещена на 180 градусов относительно первой.
		// Визуально две линии будут обвивать один конус,
		// как двойная закрученная ёлка.
		// ============================================================

		NewLine();

		for (int i = 0; i <= SpiralPointCount; ++i)
		{
			float t = (float)i / (float)SpiralPointCount;

			// 2.2f — степень сужения.
			// Чем значение больше 1.0f, тем быстрее спираль сужается при подъёме.
			float taper = pow(1.0f - t, 10.5f);

			float radius = TopRadius + (BaseRadius - TopRadius) * taper;
			int y = BaseY + (TopY - BaseY) * t;

			// Смещение Pi = 180 градусов относительно первой спирали.
			float angle = Pi + t * Turns * 2.0f * Pi;

			int x = 265.0f + cos(angle) * radius;
			int z = -465.0f + sin(angle) * radius;

			AddPointToLine({ x, y, z });
		}


		// ============================================================
		// ЛИНИЯ ОТ ПЕРВОЙ ТОЧКИ СТРОГО ВНИЗ ПО Y
		// X и Z не изменяются
		// ============================================================

		NewLine();

		AddPointToLine({ 261, 143, -465 });
		AddPointToLine({ 269, 153, -484 });
		AddPointToLine({ 278, 139, -482 });
		AddPointToLine({ 255, 110, -465 });
		AddPointToLine({ 265, 100, -465 });
		AddPointToLine({ 268, 90, -465 });
		AddPointToLine({ 265, 80, -465 });
		AddPointToLine({ 263, 70, -465 });
		AddPointToLine({ 265, 60, -465 });
		AddPointToLine({ 265, 50, -465 });
		AddPointToLine({ 265, 40, -465 });



		// ============================================================
		// ВТОРАЯ ЛИНИЯ ОТ ВТОРОЙ ТОЧКИ СТРОГО ВНИЗ ПО Y
		//
		// Она почти совпадает с первой, поскольку X/Z одинаковые.
		// Начинается на Y = 141, поэтому не будет иметь разрыва
		// с твоей второй стартовой точкой.
		// ============================================================

		NewLine();

		AddPointToLine({ 268, 142, -465 });
		AddPointToLine({ 264, 153, -441 });
		AddPointToLine({ 245, 103, -484 });
		AddPointToLine({ 273, 107, -465 });
		AddPointToLine({ 268, 57, -465 });
		AddPointToLine({ 265, 41, -473 });
		AddPointToLine({ 265, 36, -475 });
		AddPointToLine({ 265, 26, -476 });
		AddPointToLine({ 265, 20, -476 });
		AddPointToLine({ 265, 10, -475 });
		AddPointToLine({ 265, 0, -474 });
		AddPointToLine({ 265, -21, -460 });
		AddPointToLine({ 265, -51, -469 });
		AddPointToLine({ 265, -70, -452 });
		AddPointToLine({ 265, -90, -459 });
		AddPointToLine({ 265, -100, -463 });
		AddPointToLine({ 265, -110, -459 });
		AddPointToLine({ 265, -140, -465 });
		AddPointToLine({ 265, -158, -465 });
		AddPointToLine({ 312, -171, -526 });
		AddPointToLine({ 274, -176, -556 });
		AddPointToLine({ 236, -176, -512 });

		// === ЧАСТЬ 1: Старт → Закручивание косы → Первый выбор пути ===
		NewLine();  // ЯДРО косы
		AddPointToLine({ 236, -176, -512 });   // START (не меняем)
		AddPointToLine({ 214, -192, -486 });
		AddPointToLine({ 186, -214, -452 });
		AddPointToLine({ 150, -238, -414 });
		AddPointToLine({ 112, -252, -372 });
		AddPointToLine({ 76, -244, -334 });
		AddPointToLine({ 52, -220, -302 });    // вектор: (-24, +24, -32)

		NewLine();  // ЛЕВАЯ нить
		// Проверка: продолжение вектора ядра → (28, -196, -270). Совпадает с началом. OK.
		AddPointToLine({ 34, -196, -276 });
		AddPointToLine({ 8, -172, -244 });
		AddPointToLine({ -22, -158, -212 });
		AddPointToLine({ -56, -160, -184 });
		AddPointToLine({ -88, -178, -166 });
		AddPointToLine({ -113, -204, -158 });  // вектор: (-25, -26, +8)

		NewLine();  // ПРАВАЯ нить
		// Проверка: продолжение вектора ядра → (28, -196, -270), но правая нить должна стартовать
		// ПОСЛЕ ядра, а не после левой. Ставим старт на продолжении вектора ЯДРА со смещением +X.
		AddPointToLine({ 60, -244, -282 });    // старт на продолжении вектора ядра, X+8. OK.
		AddPointToLine({ 66, -272, -258 });
		AddPointToLine({ 70, -300, -232 });
		AddPointToLine({ 68, -326, -206 });
		AddPointToLine({ 58, -348, -186 });
		AddPointToLine({ 42, -362, -172 });    // вектор: (-16, -14, +14)

		NewLine();  // ВЕРХНЯЯ обвивающая
		// Проверка: продолжение вектора ядра → (28, -196, -270). Совпадает. OK.
		AddPointToLine({ 30, -200, -268 });
		AddPointToLine({ 4, -180, -238 });
		AddPointToLine({ -26, -168, -206 });
		AddPointToLine({ -58, -170, -180 });
		AddPointToLine({ -90, -188, -162 });
		AddPointToLine({ -114, -212, -154 });  // вектор: (-24, -24, +8)

		NewLine();  // НИЖНЯЯ обвивающая
		// Проверка: продолжение вектора ядра → (28, -196, -270). Совпадает. OK.
		AddPointToLine({ 64, -240, -290 });
		AddPointToLine({ 70, -268, -264 });
		AddPointToLine({ 74, -296, -238 });
		AddPointToLine({ 72, -322, -212 });
		AddPointToLine({ 62, -344, -192 });
		AddPointToLine({ 46, -358, -178 });    // вектор: (-16, -14, +14)

		// === ЧАСТЬ 2: РАЗРЫВ-ПРЫЖОК → Петля → Ветвление ===
		// СЮДА прилетают концы ЧАСТИ 1:
		//   левая:      (-113,-204,-158), вектор (-25,-26,+8)  → ожидаемая точка ~(-138,-230,-150)
		//   верхняя:    (-114,-212,-154), вектор (-24,-24,+8)  → ожидаемая точка ~(-138,-236,-146)
		//   правая:     ( 42,-362,-172), вектор (-16,-14,+14)  → ожидаемая точка ~( 26,-376,-158)
		//   нижняя:     ( 46,-358,-178), вектор (-16,-14,+14)  → ожидаемая точка ~( 30,-372,-164)

		NewLine();  // ЯДРО — уходит в петлю
		// ИСПРАВЛЕНО: старт был (-114,-232,-150) — не совпадал с продолжением левой нити.
		// Ставим точно на продолжение вектора ЛЕВОЙ нити.
		AddPointToLine({ -138, -230, -150 });  // продолжение вектора левой нити. OK.
		AddPointToLine({ -150, -252, -144 });
		AddPointToLine({ -162, -272, -138 });  // петля
		AddPointToLine({ -178, -264, -134 });
		AddPointToLine({ -170, -234, -136 });  // замыкание
		AddPointToLine({ -148, -224, -142 });  // выход, вектор: (+22, +10, -6)

		NewLine();  // ЛЕВАЯ — широкая обходная дуга
		// ИСПРАВЛЕНО: старт был (-108,-208,-160) — слишком далеко от петли.
		// Ставим на продолжение вектора выхода петли.
		AddPointToLine({ -128, -221, -148 });  // продолжение вектора петли. OK.
		AddPointToLine({ -122, -209, -153 });
		AddPointToLine({ -166, -196, -150 });
		AddPointToLine({ -190, -212, -144 });
		AddPointToLine({ -215, -240, -140 });
		AddPointToLine({ -178, -264, -128 });  // вектор: (+4, -28, -2)

		NewLine();  // ПРАВАЯ — узкая плотная спираль
		// ИСПРАВЛЕНО: старт был (-112,-250,-134) — не совпадал с продолжением вектора петли.
		// Ставим на продолжение вектора выхода петли со смещением по Y вниз.
		AddPointToLine({ -120, -224, -132 });  // продолжение вектора петли + Y-смещение. OK.
		AddPointToLine({ -136, -250, -126 });
		AddPointToLine({ -156, -270, -120 });
		AddPointToLine({ -176, -262, -116 });
		AddPointToLine({ -170, -234, -118 });
		AddPointToLine({ -146, -220, -124 });  // вектор: (+24, +14, -6)

		// === ЧАСТЬ 3: РАЗРЫВ → ВЕРТИКАЛЬНЫЙ ПРЫЖОК ВВЕРХ → Платформа ===
		// СЮДА прилетают:
		//   правая Ч2: (-146,-220,-124), вектор (+24,+14,-6) → ожидаемая ~(-122,-206,-130)

		NewLine();  // ЯДРО — вертикальный подъём
		// ИСПРАВЛЕНО: старт был (-136,-256,-124) — вектор не совпадал.
		// Ставим на продолжение вектора ПРАВОЙ нити Ч2 (она выходит последней).
		AddPointToLine({ -133, -213, -128 });  // продолжение вектора правой нити. OK.
		AddPointToLine({ -114, -188, -130 });
		AddPointToLine({ -106, -152, -114 });
		AddPointToLine({ -96, -128, -106 });
		AddPointToLine({ -84, -110, -100 });   // вектор: (+12, +18, -6)

		NewLine();  // ВЕРХНЯЯ — обходит платформу сверху
		// ИСПРАВЛЕНО: старт был (-120,-240,-134) — не совпадал.
		// Ставим на продолжение вектора подъёма ядра.
		AddPointToLine({ -72, -92, -94 });     // продолжение вектора ядра. OK.
		AddPointToLine({ -60, -76, -88 });
		AddPointToLine({ -59, -46, -83 });
		AddPointToLine({ -8, -43, -80 });
		AddPointToLine({ -9, -84, -78 });     // вектор: (+16, -10, -6)

		NewLine();  // НИЖНЯЯ — обходит платформу снизу
		// ИСПРАВЛЕНО: старт был (-150,-268,-116) — не совпадал.
		// Ставим на продолжение вектора подъёма ядра, но с Y-смещением вниз.
		AddPointToLine({ -72, -128, -94 });    // продолжение вектора ядра + Y-смещение. OK.
		AddPointToLine({ -60, -112, -88 });
		AddPointToLine({ -46, -102, -82 });
		AddPointToLine({ -30, -100, -76 });
		AddPointToLine({ -14, -110, -70 });    // вектор: (+16, -10, -6)

		NewLine();  // БОКОВАЯ — создаёт объём
		// Ставим на продолжение вектора подъёма ядра + Z-смещение вперёд.
		AddPointToLine({ -72, -110, -106 });   // продолжение вектора ядра + Z-смещение. OK.
		AddPointToLine({ -60, -94, -100 });
		AddPointToLine({ -46, -84, -94 });
		AddPointToLine({ -30, -82, -88 });
		AddPointToLine({ -14, -92, -82 });     // вектор: (+16, -10, -6)

		// === ЧАСТЬ 4: УЗКИЙ МОСТ → РАЗВОРОТ НА 180° ===
		// СЮДА прилетают все нити Ч3 почти параллельно с вектором (+16,-10,-6).
		// Ожидаемая точка старта для каждой: конец Ч3 + вектор*1.5 ≈ (+24,-15,-9).
		//   верхняя Ч3: (-14,-74,-70) → ожид. ~(10,-89,-79)
		//   нижняя  Ч3: (-14,-110,-70) → ожид. ~(10,-125,-79)
		//   боковая Ч3: (-14,-92,-82) → ожид. ~(10,-107,-91)

		NewLine();  // ЯДРО — узкий мост и разворот
		// ИСПРАВЛЕНО: старт был (-86,-126,-96) — не совпадал с продолжением нитей Ч3.
		// Ставим на продолжение вектора ВЕРХНЕЙ нити Ч3.
		AddPointToLine({ 10, -89, -79 });      // продолжение вектора верхней нити Ч3. OK.
		AddPointToLine({ 0, -96, -76 });       // мост
		AddPointToLine({ -12, -106, -74 });    // разворот начинается
		AddPointToLine({ -26, -118, -72 });    // 90°
		AddPointToLine({ -40, -134, -70 });    // 180°
		AddPointToLine({ -52, -154, -70 });    // выход, вектор: (-12, -20, 0)

		NewLine();  // ЛЕВАЯ — широкий разворот
		// ИСПРАВЛЕНО: старт был (-90,-110,-104) — не совпадал.
		// Ставим на продолжение вектора БОКОВОЙ нити Ч3 (она выше по Z).
		AddPointToLine({ 10, -107, -91 });     // продолжение вектора боковой нити Ч3. OK.
		AddPointToLine({ 0, -114, -88 });
		AddPointToLine({ -14, -124, -86 });
		AddPointToLine({ -28, -136, -84 });
		AddPointToLine({ -42, -152, -82 });
		AddPointToLine({ -54, -172, -82 });    // вектор: (-12, -20, 0)

		NewLine();  // ПРАВАЯ — плотный разворот
		// ИСПРАВЛЕНО: старт был (-82,-142,-90) — не совпадал.
		// Ставим на продолжение вектора НИЖНЕЙ нити Ч3.
		AddPointToLine({ 10, -125, -79 });     // продолжение вектора нижней нити Ч3. OK.
		AddPointToLine({ 0, -132, -76 });
		AddPointToLine({ -14, -142, -74 });
		AddPointToLine({ -28, -154, -72 });
		AddPointToLine({ -42, -170, -70 });
		AddPointToLine({ -54, -190, -70 });    // вектор: (-12, -20, 0)

		NewLine();  // ДОП. нить — обвивает разворот
		// Ставим на продолжение вектора боковой нити Ч3 со смещением по Y.
		AddPointToLine({ 10, -95, -85 });      // продолжение вектора боковой нити. OK.
		AddPointToLine({ 0, -102, -82 });
		AddPointToLine({ -14, -112, -80 });
		AddPointToLine({ -28, -124, -78 });
		AddPointToLine({ -42, -140, -76 });
		AddPointToLine({ -54, -170, -76 });    // вектор: (-12, -20, 0)

		// === ЧАСТЬ 5: ОБРАТНОЕ ДВИЖЕНИЕ → Обратная спираль ===
		// Все нити Ч4 выходят с вектором (-12, -20, 0).
		// Ожидаемая точка старта: конец Ч4 + вектор*1.2 ≈ (-14, -24, 0).
		//   ядро Ч4:    (-52,-154,-70) → ожид. ~(-66,-178,-70)
		//   левая Ч4:   (-54,-172,-82) → ожид. ~(-68,-196,-82)
		//   правая Ч4:  (-54,-190,-70) → ожид. ~(-68,-214,-70)
		//   доп Ч4:     (-54,-160,-76) → ожид. ~(-68,-184,-76)

		NewLine();  // ЯДРО — движение назад
		// ИСПРАВЛЕНО: старт был (-30,-184,-72) — не совпадал с продолжением Ч4.
		AddPointToLine({ -66, -178, -70 });    // продолжение вектора ядра Ч4. OK.
		AddPointToLine({ -78, -196, -72 });
		AddPointToLine({ -92, -212, -74 });
		AddPointToLine({ -130, -243, -84 });   // вектор: (-14, -14, -4)

		NewLine();  // ВЕРХНЯЯ обратная
		// ИСПРАВЛЕНО: старт был (-28,-178,-82) — не совпадал.
		AddPointToLine({ -68, -196, -82 });    // продолжение вектора левой нити Ч4. OK.
		AddPointToLine({ -80, -212, -84 });
		AddPointToLine({ -94, -226, -86 });
		AddPointToLine({ -120, -238, -89 });   // вектор: (-14, -12, -2)

		NewLine();  // НИЖНЯЯ обратная
		// ИСПРАВЛЕНО: старт был (-32,-190,-62) — не совпадал.
		AddPointToLine({ -68, -214, -70 });    // продолжение вектора правой нити Ч4. OK.
		AddPointToLine({ -80, -230, -72 });
		AddPointToLine({ -94, -244, -74 });
		AddPointToLine({ -130, -254, -102 });   // вектор: (-14, -12, -2)

		NewLine();  // ЗИГЗАГ
		// ИСПРАВЛЕНО: старт был (-30,-182,-76) — не совпадал.
		AddPointToLine({ -68, -184, -76 });    // продолжение вектора доп. нити Ч4. OK.
		AddPointToLine({ -78, -200, -70 });
		AddPointToLine({ -90, -216, -78 });
		AddPointToLine({ -104, -228, -72 });
		AddPointToLine({ -125, -241, -80 });   // вектор: (-14, -14, -8)

		// === ЧАСТЬ 6: ФИНАЛЬНЫЙ РЫВОК → Схождение косы ===
		// Все нити Ч5 выходят с вектором ≈ (-14, -13, -4).
		// Ожидаемая точка старта: конец Ч5 + вектор*1.2 ≈ (-17, -16, -5).
		//   ядро Ч5:     (-106,-226,-78)  → ожид. ~(-123,-242,-83)
		//   верхняя Ч5:  (-108,-238,-88)  → ожид. ~(-125,-254,-93)
		//   нижняя Ч5:   (-108,-256,-76)  → ожид. ~(-125,-272,-81)
		//   зигзаг Ч5:   (-118,-242,-80)  → ожид. ~(-135,-258,-85)

		NewLine();  // ЯДРО — финишный рывок
		// ИСПРАВЛЕНО: старт был (-74,-234,-84) — не совпадал с продолжением Ч5.
		AddPointToLine({ -123, -242, -83 });   // продолжение вектора ядра Ч5. OK.
		AddPointToLine({ -116, -228, -100 });  // рывок вверх + Z-схождение
		AddPointToLine({ -108, -218, -125 });
		AddPointToLine({ -100, -212, -148 });
		AddPointToLine({ -96, -210, -163 });   // FINISH (не меняем)

		NewLine();  // ЛЕВЫЙ финиш
		// ИСПРАВЛЕНО: старт был (-76,-244,-92) — не совпадал.
		AddPointToLine({ -125, -254, -93 });   // продолжение вектора верхней Ч5. OK.
		AddPointToLine({ -117, -240, -108 });
		AddPointToLine({ -108, -226, -128 });
		AddPointToLine({ -100, -214, -150 });
		AddPointToLine({ -96, -210, -163 });   // FINISH

		NewLine();  // ПРАВЫЙ финиш
		// ИСПРАВЛЕНО: старт был (-72,-226,-76) — не совпадал.
		AddPointToLine({ -125, -272, -81 });   // продолжение вектора нижней Ч5. OK.
		AddPointToLine({ -117, -256, -96 });
		AddPointToLine({ -108, -238, -120 });
		AddPointToLine({ -100, -220, -146 });
		AddPointToLine({ -96, -210, -163 });   // FINISH

		NewLine();  // ДОП. финишная нить
		// ИСПРАВЛЕНО: старт был (-75,-238,-88) — не совпадал.
		AddPointToLine({ -135, -258, -85 });   // продолжение вектора зигзага Ч5. OK.
		AddPointToLine({ -124, -244, -102 });
		AddPointToLine({ -112, -230, -126 });
		AddPointToLine({ -102, -218, -150 });
		AddPointToLine({ -96, -210, -163 });   // FINISH
		// ============= ===============================================
		// Л3			 
		// ============================================================




		// ============================================================
		// Л4
		// ============================================================




		// ============================================================
		// Л5
		// ============================================================




		////====================
		//// 14 -> 12
		////====================
		//NewLine();
		//AddPointToLine({ -673, -170, 686 });
		//AddPointToLine({ -653, -137, 696 });
		//AddPointToLine({ -633, -104, 705 });
		//AddPointToLine({ -613, -70, 715 });
		//AddPointToLine({ -594, -37, 725 });
		//AddPointToLine({ -574, -4, 735 });
		//AddPointToLine({ -554, 30, 745 });
		//
		//
		////====================
		//// 12 -> 17
		////====================
		//NewLine();
		//AddPointToLine({ -554, 30, 745 });
		//AddPointToLine({ -506, -44, 766 });
		//AddPointToLine({ -459, -117, 794 });
		//AddPointToLine({ -411, -190, 804 });
		//AddPointToLine({ -363, -264, 830 });
		//AddPointToLine({ -316, -337, 851 });
		//AddPointToLine({ -268, -410, 872 });
		//
		//
		////====================
		//// 2 -> 17
		////====================
		//NewLine();
		//AddPointToLine({ -560, 110, 1060 });
		//AddPointToLine({ -511, 23, 1036 });
		//AddPointToLine({ -463, -64, 1012 });
		//AddPointToLine({ -414, -150, 988 });
		//AddPointToLine({ -365, -237, 964 });
		//AddPointToLine({ -317, -324, 940 });
		//AddPointToLine({ -268, -410, 872 });
		//
		//
		////====================
		//// 17 -> 11
		////====================
		//NewLine();
		//AddPointToLine({ -268, -410, 872 });
		//AddPointToLine({ -183, -317, 902 });
		//AddPointToLine({ -117, -224, 932 });
		//AddPointToLine({ -38, -130, 962 });
		//AddPointToLine({ 74, -37, 992 });
		//AddPointToLine({ 159, 56, 1022 });
		//AddPointToLine({ 244, 150, 1051 });
		//
		//
		////====================
		//// 17 -> 5
		////====================
		//NewLine();
		//AddPointToLine({ -268, -410, 872 });
		//AddPointToLine({ -210, -290, 786 });
		//AddPointToLine({ -152, -170, 701 });
		//AddPointToLine({ -94, -50, 615 });
		//AddPointToLine({ -36, 70, 530 });
		//AddPointToLine({ 22, 190, 444 });
		//AddPointToLine({ 80, 310, 360 });
		//
		//
		////====================
		//// 5 -> 15
		////====================
		//NewLine();
		//AddPointToLine({ 80, 310, 360 });
		//AddPointToLine({ 205, 190, 207 });
		//AddPointToLine({ 331, 70, 53 });
		//AddPointToLine({ 456, -50, -100 });
		//AddPointToLine({ 581, -170, -253 });
		//AddPointToLine({ 707, -290, -407 });
		//AddPointToLine({ 832, -410, -560 });
		//
		//
		////====================
		//// 5 -> 4
		////====================
		//NewLine();
		//AddPointToLine({ 80, 310, 360 });
		//AddPointToLine({ 166, 233, 340 });
		//AddPointToLine({ 251, 156, 310 });
		//AddPointToLine({ 337, 80, 270 });
		//AddPointToLine({ 423, 3, 220 });
		//AddPointToLine({ 528, -74, 140 });
		//AddPointToLine({ 620, -150, 50 });
		//
		//
		////====================
		//// 4 -> 6
		////====================
		//NewLine();
		//AddPointToLine({ 620, -150, 50 });
		//AddPointToLine({ 627, -130, 70 });
		//AddPointToLine({ 633, -110, 100 });
		//AddPointToLine({ 640, -90, 120 });
		//AddPointToLine({ 647, -70, 140 });
		//AddPointToLine({ 653, -50, 150 });
		//AddPointToLine({ 660, -30, 160 });
		//
		//
		////====================
		//// 6 -> 16
		////====================
		//NewLine();
		//AddPointToLine({ 660, -30, 160 });
		//AddPointToLine({ 727, -60, 180 });
		//AddPointToLine({ 793, -90, 200 });
		//AddPointToLine({ 860, -120, 220 });
		//AddPointToLine({ 927, -150, 240 });
		//AddPointToLine({ 993, -180, 255 });
		//AddPointToLine({ 920, -210, 260 });


		//============================================================
		// ЗВЁЗДЫ
		//============================================================

		//NewStar({
		//	.x = -740,
		//	.y = 30,
		//	.z = 800,
		//	.rad = 7,
		//	.r = 100,
		//	.g = 0,
		//	.b = 0,
		//	.brightness = 100
		//	});
		//
		//NewStar({
		//	.x = -560,
		//	.y = 110,
		//	.z = 1060,
		//	.rad = 7,
		//	.r = 100,
		//	.g = 0,
		//	.b = 0,
		//	.brightness = 100
		//	});

		NewStar({
			.x = 508,
			.y = 110,
			.z = -550,
			.rad = 7,
			.r = 100,
			.g = 0,
			.b = 0,
			.brightness = 100
			});


		NewStar({
			.x = 277,
			.y = -181,
			.z = -510,
			.rad = 27,
			.r = 100,
			.g = 4,
			.b = 1,
			.brightness = 100
			});


		//NewStar({
		//	.x = 620,
		//	.y = -150,
		//	.z = 50,
		//	.rad = 7,
		//	.r = 100,
		//	.g = 100,
		//	.b = 0,
		//	.brightness = 100
		//	});
		//
		//NewStar({
		//	.x = 80,
		//	.y = 310,
		//	.z = 360,
		//	.rad = 7,
		//	.r = 0,
		//	.g = 100,
		//	.b = 0,
		//	.brightness = 100
		//	});
		//
		//NewStar({
		//	.x = 660,
		//	.y = -30,
		//	.z = 160,
		//	.rad = 7,
		//	.r = 100,
		//	.g = 100,
		//	.b = 0,
		//	.brightness = 100
		//	});
		//
		//NewStar({
		//	.x = 279,
		//	.y = 110,
		//	.z = -1134,
		//	.rad = 7,
		//	.r = 100,
		//	.g = 0,
		//	.b = 0,
		//	.brightness = 100
		//	});

		NewStar({
			.x = -402,
			.y = 110,
			.z = 10,
			.rad = 7,
			.r = 0,
			.g = 100,
			.b = 0,
			.brightness = 100
			});

		//NewStar({
		//	.x = -809,
		//	.y = 50,
		//	.z = 534,
		//	.rad = 7,
		//	.r = 100,
		//	.g = 0,
		//	.b = 0,
		//	.brightness = 100
		//	});
		//
		//NewStar({
		//	.x = -402,
		//	.y = -290,
		//	.z = -589,
		//	.rad = 7,
		//	.r = 100,
		//	.g = 100,
		//	.b = 0,
		//	.brightness = 100
		//	});
		//
		//NewStar({
		//	.x = 244,
		//	.y = 150,
		//	.z = 1051,
		//	.rad = 7,
		//	.r = 100,
		//	.g = 0,
		//	.b = 0,
		//	.brightness = 100
		//	});

		//NewStar({
		//	.x = -554,
		//	.y = 30,
		//	.z = 745,
		//	.rad = 7,
		//	.r = 0,
		//	.g = 0,
		//	.b = 100,
		//	.brightness = 100
		//	});

		NewStar({
			.x = -89,
			.y = -210,
			.z = -163,
			.rad = 7,
			.r = 100,
			.g = 100,
			.b = 0,
			.brightness = 100
			});

		//NewStar({
		//	.x = -673,
		//	.y = -170,
		//	.z = 686,
		//	.rad = 7,
		//	.r = 0,
		//	.g = 0,
		//	.b = 100,
		//	.brightness = 100
		//	});
		//
		//NewStar({
		//	.x = 832,
		//	.y = -410,
		//	.z = -560,
		//	.rad = 7,
		//	.r = 100,
		//	.g = 0,
		//	.b = 0,
		//	.brightness = 100
		//	});
		//
		//NewStar({
		//	.x = 920,
		//	.y = -210,
		//	.z = 260,
		//	.rad = 7,
		//	.r = 100,
		//	.g = 0,
		//	.b = 0,
		//	.brightness = 100
		//	});
		//
		//NewStar({
		//	.x = -268,
		//	.y = -410,
		//	.z = 872,
		//	.rad = 7,
		//	.r = 0,
		//	.g = 0,
		//	.b = 100,
		//	.brightness = 100
		//	});


#endif


		/*for (int i = 0; i < starsCount; i++)
		{
			// Начинаем с i + 1, чтобы не проверять i==j и не дублировать пары (j,i)
			for (int j = i + 1; j < starsCount; j++)
			{
				float4 start = gemini[i];
				float4 end = gemini[j];

				// Проверка дистанции в исходном диапаоне -1...1
				if (distance(start, end) < .75)
				{
					NewLine();
					int seg = 10;
					for (int k = 0; k <= seg; k++)
					{
						float4 p = lerp3(start, end, k / (float)seg);

						float rs = .02*sin((k / (float)seg)*PI);
						p.x += getRandFloat()*rs;
						p.y += getRandFloat()*rs;
						p.z += getRandFloat()*rs;

						// Масштабируем координаты точек для игрового мира
						float scale = 600;
						p.x *= scale;
						p.y *= scale;
						p.z *= scale;

						AddPoint(p);
					}
				}
			}
		}*/


		//------------end user space---------------
		//-----------------------------------------

		double tSec = timer::GetCounter() * 0.001;    // секунды
		double lineDistortion = 2.0 + 0.45 * sin(tSec * 0.25); // таймер

		for (int j = 0; j < starLineList.lineCount; j++)
		{
			smoothStarline(starLineList.line[j]);
			PostProcessLine(starLineList.line[j], lineDistortion);
			BuildLineAABB(starLineList.line[j]);
			//Starline(starLineList.line[j], 3*12. / starLineList.line[j].basePointCount);
		}

		/*char msg[256];
		sprintf_s(msg, sizeof(msg), "initPatches: Processed %d lines\n", starLineList.lineCount);
		OutputDebugStringA(msg);*/

		/*pathTime /= 100.;

		for (int j = 0; j < 3; j++)
		{
			ln = j;
			SetPointCountInLine({ ln,7 });
			pt = 0;
			for (int i = 0; i < 7; i++)
			{
				float4 pos;
				float amp = 10 * 10000 * ((i+1) / (j + .3) + 4);
				//pos.x = amp * sin(i * 13 + pathTime);
				//pos.y = amp * cos(i * 14 + pathTime);
				//pos.z = amp * sin(i * 15 + pathTime);

				auto v = GetPerlinNoiseVector3(ln+i * .13 + pathTime, ln+i * .25 + pathTime, ln+i * .37 + pathTime) * amp;
				pos.x = XMVectorGetX(v);
				pos.y = XMVectorGetY(v);
				pos.z = XMVectorGetZ(v);

				SetPointPosInLine({ ln,pt++, (int)pos.x,(int)pos.y,(int)pos.z,0,10000 });

			}

			smoothStarline(starLineList.line[ln], 7);
		}


		//
		*/
	}

	float4 hero_pos;

	bool IsLineInsideFrustum(const starline& line)
	{
		// ОТЛАДКА: проверяем инициализацию AABB
		if (!line.aabbValid)
		{
			// Линия не имеет валидный AABB, значит BuildLineAABB не был вызван
			// или pointCount == 0. Включаем её всё равно для отладки.
			return true;  // Временно: включаем все линии
		}

		const float minX = line.aabbMin.x;
		const float minY = line.aabbMin.y;
		const float minZ = line.aabbMin.z;

		const float maxX = line.aabbMax.x;
		const float maxY = line.aabbMax.y;
		const float maxZ = line.aabbMax.z;

		XMVECTOR corners[8] =
		{
			XMVectorSet(minX, minY, minZ, 1.0f),
			XMVectorSet(maxX, minY, minZ, 1.0f),
			XMVectorSet(minX, maxY, minZ, 1.0f),
			XMVectorSet(maxX, maxY, minZ, 1.0f),

			XMVectorSet(minX, minY, maxZ, 1.0f),
			XMVectorSet(maxX, minY, maxZ, 1.0f),
			XMVectorSet(minX, maxY, maxZ, 1.0f),
			XMVectorSet(maxX, maxY, maxZ, 1.0f)
		};

		// Рендер использует либо камеру редактора, либо матрицы, записанные в
		// constant buffer. Не следует всегда брать viewCam: при отключённом
		// override она содержит неактуальную матрицу.
		XMMATRIX view;
		XMMATRIX proj;

#if EditMode
		if (Camera::viewCam.overRide)
		{
			view = Camera::viewCam.view;
			proj = Camera::viewCam.proj;
		}
		else
#endif
		{
			// В constant buffer матрицы транспонированы для HLSL mul(vector, matrix).
			view = XMMatrixTranspose(ConstBuf::camera.view[0]);
			proj = XMMatrixTranspose(ConstBuf::camera.proj[0]);
		}

		// World -> View -> Clip
		for (int i = 0; i < 8; ++i)
		{
			corners[i] = XMVector4Transform(corners[i], view);
			corners[i] = XMVector4Transform(corners[i], proj);
		}

		// DirectX LH clip space:
		//
		// -w <= x <= w
		// -w <= y <= w
		//    0 <= z <= w
		//
		// Если все 8 углов находятся за одной
		// плоскостью — весь AABB снаружи.

		for (int plane = 0; plane < 6; ++plane)
		{
			bool allOutside = true;

			for (int i = 0; i < 8; ++i)
			{
				float x = XMVectorGetX(corners[i]);
				float y = XMVectorGetY(corners[i]);
				float z = XMVectorGetZ(corners[i]);
				float w = XMVectorGetW(corners[i]);

				bool inside = false;

				switch (plane)
				{
				case 0: // left
					inside = x >= -w;
					break;

				case 1: // right
					inside = x <= w;
					break;

				case 2: // bottom
					inside = y >= -w;
					break;

				case 3: // top
					inside = y <= w;
					break;

				case 4: // near
					inside = z >= 0.0f;
					break;

				case 5: // far
					inside = z <= w * 1.2f;
					break;
				}

				if (inside)
				{
					allOutside = false;
					break;
				}
			}

			if (allOutside)
				return false;
		}

		return true;
	}


	float CalculateLineLength(const starline& line)
	{
		float length = 0.0f;

		for (int j = 1; j < line.pointCount; ++j)
		{
			const float4& a = line.point[j - 1];
			const float4& b = line.point[j];

			const float dx = b.x - a.x;
			const float dy = b.y - a.y;
			const float dz = b.z - a.z;

			length += sqrtf(dx * dx + dy * dy + dz * dz);
		}

		return length;
	}

	int CalculateParticlesCount(
		const starline& line,
		int baseParticles,
		float referenceLength = 200.0f) //длинна базовой линии, на которую приходится baseParticles (чем больше число, тем менее четкие линии)
		// на 1000 видно слабовато, но эффект будто линии из туманностей создаются, меньше 300 уже лагает сильно
	{
		if (line.pointCount < 2 || baseParticles <= 0)
			return 1;

		const float length = CalculateLineLength(line);

		if (length <= 0.0f)
			return 1;

		const float scaled =
			baseParticles * length / referenceLength;

		return static_cast<int>(ceilf(scaled)) > 1
			? static_cast<int>(ceilf(scaled))
			: 1;
	}


	cmd(Maze, int count, int skipper, pMode mode, int r, int g, int b)
	{
		reflect;

		psModeSet(in.mode);

		for (int i = 0; i < starLineList.lineCount; i++)
		{
			// Frustum culling: пропускаем невидимые линии.
			if (!IsLineInsideFrustum(starLineList.line[i]))
				continue;

			const auto& line = starLineList.line[i];

			// Рассчитываем число частиц отдельно для каждой линии.
			const int particlesCount =
				CalculateParticlesCount(line, in.count);

			const int drawCount =
				particlesCount / (in.skipper > 0 ? in.skipper : 1);

			const int safeDrawCount = drawCount > 0 ? drawCount : 1;

			const int gX = static_cast<int>(
				sqrtf(static_cast<float>(safeDrawCount)));

			const int gY = gX;

			vs::maze = {
				.params = {
					.model = XMMatrixTranspose(
						XMMatrixTranslation(0, 0, 0)),
					.gX = gX,
					.gY = gY,
					.mode = (int)in.mode,
					.skipper = in.skipper,
					.heroPosition = hero_pos,
					.base_color = float4(
						in.r / 100.0f,
						in.g / 100.0f,
						in.b / 100.0f,
						1),
				},
			};

			vs::maze.params.particlesCount = particlesCount;
			vs::maze.params.basePointsCount = line.pointCount;

			for (int j = 0; j < line.pointCount; j++)
			{
				vs::maze.params.basePoint[j] = line.point[j];
			}

			vs::maze.set();

			Drawer::NullDrawer({ 1, safeDrawCount });
		}
	}


	/*
	cmd(Maze, int count, int skipper, pMode mode, int r, int g, int b)
	{
		reflect;

		int gX = sqrt(in.count / in.skipper);
		int gY = sqrt(in.count / in.skipper);

		psModeSet(in.mode);

		for (int i = 0; i < starLineList.lineCount; i++)
		{
			// Frustum culling: пропускаем линии вне видимой области.
			if (!IsLineInsideFrustum(starLineList.line[i]))
				continue;

			vs::maze = {
				.params = {
					.model = XMMatrixTranspose(XMMatrixTranslation(0,0,0)),
					.gX = gX,
					.gY = gY,
					.mode = (int)in.mode,
					.skipper = in.skipper,
					.heroPosition = hero_pos,
					.base_color = float4(in.r / 100.,in.g / 100.,in.b / 100.,1),
				},
			};

			vs::maze.params.particlesCount = in.count;
			vs::maze.params.basePointsCount = starLineList.line[i].pointCount;

			for (int j = 0; j < starLineList.line[i].pointCount; j++)
			{
				vs::maze.params.basePoint[j] = starLineList.line[i].point[j];
			}

			vs::maze.set();

			Drawer::NullDrawer({ 1,in.count / in.skipper });
		}

	}
	*/

	int starStencilTarget = 0;

	cmd(AllStars, int count, int skipper, pMode mode, int r, int g, int b, triMode tMode)
	{
		reflect;

		int gX = sqrt(in.count / in.skipper);
		int gY = sqrt(in.count / in.skipper);

		if (in.tMode == triMode::on)
		{
			Culling::Set({ cullmode::front });
			DepthBuf::Mode({ depthmode::off });

			if (starStencilTarget == 2)
			{
				DepthBuf::Mode({ depthmode::off });
			}

			BlendMode::Set({
				.mode = blendmode::on,
				.op = blendop::add
				});
		}
		else
		{
			psModeSet2(in.mode);

			Culling::Set({ cullmode::off });
			DepthBuf::Mode({ depthmode::readonly });
			BlendMode::Set({
				.mode = blendmode::on,
				.op = blendop::add
				});
		}

		for (int i = 0; i < starLineList.lineCount; i++)
		{
			if (starLineList.line[i].pointCount != 1) continue;//skip all paths

			auto sd = starLineList.line[i].point[0];

			int count = 500000;

			int w = sd.w;
			if (in.tMode == triMode::on)
			{
				gX = 64;
				gY = 32;


				if (starStencilTarget == 1)
				{
					//	w *= .975;
				}

				if (starStencilTarget == 2)
				{
					//w *= 1.15;
				}

				auto sd = starLineList.line[i].point[0];
				ps::starTri.params = {
						.PosRad = float4(sd.x,sd.y,sd.z,sd.w)

				};

				ps::starTri.set();

			}

			vs::star = {
				.params = {
					.model = XMMatrixTranspose(XMMatrixTranslation(0,0,0)),
					.gX = gX,
					.gY = gY,
					.mode = (int)in.mode,
					.skipper = 0,
					.base_color = starLineList.line[i].baseColor,
					.PosRad = float4(sd.x,sd.y,sd.z,w),
					.triMode = (int)in.tMode
				},
			};


			vs::star.set();

			if (in.tMode == triMode::on) {
				Drawer::NullDrawerTri({ gX * gY * 2, 1 });
			}
			else
			{
				Drawer::NullDrawer({ 1,in.count / in.skipper });
			}

		}

		psModeSet(in.mode);

		Culling::Set({ cullmode::off });
		DepthBuf::Mode({ depthmode::readonly });
		BlendMode::Set({
			.mode = blendmode::on,
			.op = blendop::add
			});
	}

	cmd(Rocks, int count, int skipper, pMode mode, int r, int g, int b)
	{
		reflect;

		int gX = sqrt(in.count / in.skipper);
		int gY = sqrt(in.count / in.skipper);

		psModeSet(in.mode);

		vs::rocks = {
			.params = {
				.model = XMMatrixTranspose(XMMatrixTranslation(0,0,0)),
				.gX = gX,
				.gY = gY,
				.mode = (int)in.mode,
				.skipper = in.skipper,
				.base_color = float4(in.r / 100.,in.g / 100.,in.b / 100.,1)
			},
		};

		vs::rocks.set();

		Drawer::NullDrawer({ 1,(int)gX * (int)gY });


	}

	cmd(Transporter, int count, int skipper, pMode mode, int r, int g, int b)
	{
		reflect;

		int gX = sqrt(in.count / in.skipper);
		int gY = sqrt(in.count / in.skipper);

		psModeSet(in.mode);

		vs::transporter = {
			.params = {
				.model = XMMatrixTranspose(XMMatrixTranslation(0,0,0)),
				.gX = gX,
				.gY = gY,
				.mode = (int)in.mode,
				.skipper = in.skipper,
				.base_color = float4(in.r / 100.,in.g / 100.,in.b / 100.,1)
			},
		};

		vs::transporter.set();

		Drawer::NullDrawer({ 1,(int)gX * (int)gY });


	}

	cmd(Islands, int count; int skipper; pMode mode; int r; int g; int b;)
	{
		reflect;

		int gX = sqrt(in.count / in.skipper);
		int gY = sqrt(in.count / in.skipper);

		psModeSet(in.mode);

		vs::islands = {
			.params = {
				.model = XMMatrixTranspose(XMMatrixTranslation(0,0,0)),
				.gX = gX,
				.gY = gY,
				.mode = (int)in.mode,
				.skipper = in.skipper,
				.base_color = float4(in.r / 100.,in.g / 100.,in.b / 100.,1)
			},
		};

		vs::islands.set();

		Drawer::NullDrawer({ 1,(int)gX * (int)gY });


	}

	cmd(Waterfall, int count, int skipper, pMode mode, int r, int g, int b)
	{
		reflect;

		int gX = sqrt(in.count / in.skipper);
		int gY = sqrt(in.count / in.skipper);

		psModeSet(in.mode);

		vs::waterfall = {
			.params = {
				.model = XMMatrixTranspose(XMMatrixTranslation(0,0,0)),
				.gX = gX,
				.gY = gY,
				.mode = (int)in.mode,
				.skipper = in.skipper,
				.base_color = float4(in.r / 100.,in.g / 100.,in.b / 100.,1)
			},
		};

		vs::waterfall.set();

		Drawer::NullDrawer({ 1,(int)gX * (int)gY });


	}

	void DoubleStar(int count, int skipper, pMode mode)
	{
		int gX = sqrt(count / skipper);
		int gY = sqrt(count / skipper);

		psModeSet(mode);

		vs::fish = {
			.params = {
				.model = XMMatrixTranspose(XMMatrixTranslation(0,0,0)),
				.gX = gX,
				.gY = gY,
				.mode = (int)mode,
				.skipper = skipper,
			},
		};

		vs::fish.set();

		Drawer::NullDrawer({ 1, (int)gX * (int)gY });
	}

	void Tree(int count, int skipper, pMode mode)
	{
		int gX = sqrt(count / skipper);
		int gY = sqrt(count / skipper);

		psModeSet(mode);

		vs::tree = {
			.params = {
				.model = XMMatrixTranspose(XMMatrixTranslation(0,0,0)),
				.gX = gX,
				.gY = gY,
				.mode = (int)mode,
				.skipper = skipper,
			},
		};

		vs::tree.set();

		Drawer::NullDrawer({ 1,(int)gX * (int)gY });
	}

	void Libra_spheres(int count, int skipper, pMode mode)
	{
		int gX = sqrt(count / skipper);
		int gY = sqrt(count / skipper);

		psModeSet(mode);

		vs::libra_sph = {
			.params = {
				.model = XMMatrixTranspose(XMMatrixTranslation(0,0,0)),
				.gX = gX,
				.gY = gY,
				.mode = (int)mode,
				.skipper = skipper,
			},
		};

		vs::libra_sph.set();

		Drawer::NullDrawer({ 1, (int)gX * (int)gY });
	}

	void Pillars(int count, int skipper, pMode mode)
	{
		int gX = sqrt(count / skipper);
		int gY = sqrt(count / skipper);

		psModeSet(mode);

		vs::pillars = {
			.params = {
				.model = XMMatrixTranspose(XMMatrixTranslation(0,0,0)),
				.gX = gX,
				.gY = gY,
				.mode = (int)mode,
				.skipper = skipper,
			},
		};

		vs::pillars.set();

		Drawer::NullDrawer({ 1, (int)gX * (int)gY });
	}

	void OuterSpace(int count, int skipper, pMode mode)
	{
		int gX = sqrt(count / skipper);
		int gY = sqrt(count / skipper);

		psModeSet(mode);

		vs::space = {
			.params = {
				.model = XMMatrixTranspose(XMMatrixTranslation(0,0,0)),
				.gX = gX,
				.gY = gY,
				.mode = (int)mode,
				.skipper = skipper,
			},
		};

		vs::space.set();

		Drawer::NullDrawer({ 1,(int)gX * (int)gY });
	}

	void NeutronStar(int count, int skipper, pMode mode)
	{
		int gX = sqrt(count / skipper);
		int gY = sqrt(count / skipper);

		psModeSet(mode);

		vs::neitron_star = {
			.params = {
				.model = XMMatrixTranspose(XMMatrixTranslation(0,0,0)),
				.gX = gX,
				.gY = gY,
				.mode = (int)mode,
				.skipper = skipper,
			},
		};

		vs::neitron_star.set();

		Drawer::NullDrawer({ 1, (int)gX * (int)gY });
	}

	cmd(DoubleTwo, int count, int skipper, pMode mode, int r, int g, int b)
	{
		reflect;
		float r = in.r / 100.f;
		float g = in.g / 100.f;
		float b = in.b / 100.f;
		float4 base_color = float4(r, g, b, 1);

		int gX = sqrt(in.count / in.skipper);
		int gY = sqrt(in.count / in.skipper);

		psModeSet(in.mode);

		vs::galaxy_2 = {
			.params = {
				.model = XMMatrixTranspose(XMMatrixTranslation(0,0,0)),
				.gX = gX,
				.gY = gY,
				.mode = (int)in.mode,
				.skipper = in.skipper,
				.base_color = base_color
			},
		};

		vs::galaxy_2.set();

		Drawer::NullDrawer({ 1,(int)gX * (int)gY });

	}

	cmd(Galaxy, int count, int skipper, pMode mode, int r, int g, int b)
	{
		reflect;
		float r = in.r / 100.f;
		float g = in.g / 100.f;
		float b = in.b / 100.f;
		float4 base_color = float4(r, g, b, 1);

		int gX = sqrt(in.count / in.skipper);
		int gY = sqrt(in.count / in.skipper);

		psModeSet(in.mode);

		vs::galaxy = {
			.params = {
				.model = XMMatrixTranspose(XMMatrixTranslation(0,0,0)),
				.gX = gX,
				.gY = gY,
				.mode = (int)in.mode,
				.skipper = in.skipper,
				.base_color = base_color
			},
		};

		vs::galaxy.set();

		Drawer::NullDrawer({ 1,(int)gX * (int)gY });

	}

	cmd(Libra, int quality)
	{
		reflect;

		int pillars_cnt = 1000 * 1000;
		int outerSpace_cnt = 6853 / in.quality;
		int galaxy_cnt = 182361 / in.quality;

		//hi
		RenderTarget::Set({ texture::pBuf,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		Tree(pillars_cnt, 1, pMode::point);
		Libra_spheres(256 * 256, 1, pMode::point);
		InsideNebula({ pillars_cnt,1,pMode::point,100,252,400 });
		OuterSpace(outerSpace_cnt, 1, pMode::point);
		Galaxy({ galaxy_cnt,14,pMode::point,254,220,41 });

		//mid
		RenderTarget::Set({ texture::pBufMid,0 });
		RenderTarget::Clear({ 0,0,0,0 });
		Galaxy({ galaxy_cnt, 4, pMode::glow ,254,220,41 });

		//low
		RenderTarget::Set({ texture::pBufLow,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		Tree(pillars_cnt, 1394 / 2, pMode::glow);
		InsideNebula({ pillars_cnt,1394,pMode::glow,100,202,400 });
		Libra_spheres(256 * 256, 143, pMode::glow);
		OuterSpace(outerSpace_cnt, 64, pMode::glow);


	}

	cmd(Aquarius, int quality)
	{
		reflect;

		int pillars_cnt = 2000 * 1000;
		int outerSpace_cnt = 6853 / in.quality;
		int galaxy_cnt = 182361 / in.quality;

		//hi
		RenderTarget::Set({ texture::pBuf,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		Blob({ pillars_cnt,1,pMode::point,100,252,500 });
		Islands({ pillars_cnt / 2,1,pMode::point,130,112,10 });
		Waterfall({ pillars_cnt / 4,1,pMode::point,30,352,1100 });
		OuterSpace(outerSpace_cnt, 1, pMode::point);
		//		Galaxy({ galaxy_cnt,14,pMode::point,254,220,41 });

				//mid
		RenderTarget::Set({ texture::pBufMid,0 });
		RenderTarget::Clear({ 0,0,0,0 });
		Blob({ pillars_cnt,194,pMode::glow,100,252,600 });

		//low
		RenderTarget::Set({ texture::pBufLow,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		//Blob({ pillars_cnt,1394,pMode::glow,100,252,600 });
		OuterSpace(outerSpace_cnt, 64, pMode::glow);


	}

	cmd(Crab, int quality)
	{
		reflect;

		int pillars_cnt = 2000 * 1000;
		int outerSpace_cnt = 6853 / in.quality;
		int galaxy_cnt = 182361 / in.quality;

		//hi
		RenderTarget::Set({ texture::pBuf,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		Pearl({ pillars_cnt,1,pMode::point,600,252,100 });
		InsideNebula({ pillars_cnt / 2, 1, pMode::point ,1500,100,00 });
		//Islands({ pillars_cnt / 2,1,pMode::point,130,112,10 });
		//Waterfall({ pillars_cnt / 4,1,pMode::point,30,352,1100 });
		OuterSpace(outerSpace_cnt, 1, pMode::point);
		//		Galaxy({ galaxy_cnt,14,pMode::point,254,220,41 });

				//mid
		RenderTarget::Set({ texture::pBufMid,0 });
		RenderTarget::Clear({ 0,0,0,0 });
		Pearl({ pillars_cnt,194,pMode::glow,600,252,100 });

		//low
		RenderTarget::Set({ texture::pBufLow,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		//Blob({ pillars_cnt,1394,pMode::glow,100,252,600 });
		OuterSpace(outerSpace_cnt, 64, pMode::glow);


	}

	cmd(LeoBigStar, int quality)
	{
		reflect;

		int pillars_cnt = 2000 * 1000;
		int outerSpace_cnt = 6853 / in.quality;
		int galaxy_cnt = 182361 / in.quality;

		//hi
		RenderTarget::Set({ texture::pBuf,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		LeoStar({ pillars_cnt,1,pMode::point,600,252,100 });
		//InsideNebula({ pillars_cnt / 2, 1, pMode::point ,1500,100,00 });
		//Islands({ pillars_cnt / 2,1,pMode::point,130,112,10 });
		//Waterfall({ pillars_cnt / 4,1,pMode::point,30,352,1100 });
		OuterSpace(outerSpace_cnt, 1, pMode::point);
		//		Galaxy({ galaxy_cnt,14,pMode::point,254,220,41 });

				//mid
		RenderTarget::Set({ texture::pBufMid,0 });
		RenderTarget::Clear({ 0,0,0,0 });
		LeoStar({ pillars_cnt,194,pMode::glow,600,252,100 });

		//low
		RenderTarget::Set({ texture::pBufLow,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		//Blob({ pillars_cnt,1394,pMode::glow,100,252,600 });
		OuterSpace(outerSpace_cnt, 64, pMode::glow);


	}

	cmd(Capri, int quality)
	{
		reflect;

		int pillars_cnt = 2000 * 1000;
		int outerSpace_cnt = 6853 / in.quality;
		int galaxy_cnt = 182361 / in.quality;

		//hi
		RenderTarget::Set({ texture::pBuf,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		CapStar({ pillars_cnt,1,pMode::point,100,252,1400 });
		//InsideNebula({ pillars_cnt / 2, 1, pMode::point ,1500,100,00 });
		//Islands({ pillars_cnt / 2,1,pMode::point,130,112,10 });
		//Waterfall({ pillars_cnt / 4,1,pMode::point,30,352,1100 });
		OuterSpace(outerSpace_cnt, 1, pMode::point);
		//		Galaxy({ galaxy_cnt,14,pMode::point,254,220,41 });

				//mid
		RenderTarget::Set({ texture::pBufMid,0 });
		RenderTarget::Clear({ 0,0,0,0 });
		CapStar({ pillars_cnt,194,pMode::glow,100,252,1400 });

		//low
		RenderTarget::Set({ texture::pBufLow,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		//Blob({ pillars_cnt,1394,pMode::glow,100,252,600 });
		OuterSpace(outerSpace_cnt, 64, pMode::glow);


	}

	cmd(Taurus, int quality)
	{
		reflect;

		int pillars_cnt = 2000 * 1000;
		int outerSpace_cnt = 6853 / in.quality;
		int galaxy_cnt = 182361 / in.quality;

		//hi
		RenderTarget::Set({ texture::pBuf,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		Tau({ pillars_cnt,1,pMode::point,100,252,1400 });
		//InsideNebula({ pillars_cnt / 2, 1, pMode::point ,1500,100,00 });
		//Islands({ pillars_cnt / 2,1,pMode::point,130,112,10 });
		//Waterfall({ pillars_cnt / 4,1,pMode::point,30,352,1100 });
		OuterSpace(outerSpace_cnt, 1, pMode::point);
		//		Galaxy({ galaxy_cnt,14,pMode::point,254,220,41 });

				//mid
		RenderTarget::Set({ texture::pBufMid,0 });
		RenderTarget::Clear({ 0,0,0,0 });
		Tau({ pillars_cnt,194,pMode::glow,100,252,1400 });

		//low
		RenderTarget::Set({ texture::pBufLow,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		//Blob({ pillars_cnt,1394,pMode::glow,100,252,600 });
		OuterSpace(outerSpace_cnt, 64, pMode::glow);


	}



	cmd(Girl, int quality, int xPos, int yPos, int zPos, int brightness, int tickness, switcher stencil)
	{
		reflect;

		//Object::Capri({ .quality = 1 });

		int pillars_cnt2 = 2000 * 1000;

		int pillars_cnt = 3725442 / in.quality;
		int outerSpace_cnt = 6853 / in.quality;
		int neutronStar_cnt = 279620 / in.quality;
		int galaxy_cnt = 182361 / in.quality;

		//hi
		RenderTarget::Set({ texture::pBuf,0 });

		starStencilTarget = 0;
		AllStars({ 100000,1,pMode::point,1000,200,10,triMode::on });

		vrg({ pillars_cnt / 2,1,pMode::point,1390,925,111 });
		Maze({ 200000,1,pMode::point,1390,925,111 });

		OuterSpace(outerSpace_cnt, 1, pMode::point);
		//NeutronStar(neutronStar_cnt, 1, pMode::point);

		//Galaxy({ galaxy_cnt, 14, pMode::point ,100,200,300 });

		//RenderTarget::Set({ texture::pBuf,0 });
		//RenderTarget::Clear({ 0,0,0,0 });

		//call show obj

		Culling::Set({ cullmode::off });
		DepthBuf::Mode({ depthmode::off });

		//mid
		RenderTarget::Set({ texture::pBufMid,0 });
		vrg({ pillars_cnt,94,pMode::glow,20,30,75 });
		Maze({ 200000,94,pMode::glow,20,30,75 });

		//Galaxy({ galaxy_cnt, 4, pMode::glow ,100,200,300 });

		//low
		RenderTarget::Set({ texture::pBufLow,0 });


		//Pillars(pillars_cnt, 10394, pMode::glow);
		OuterSpace(outerSpace_cnt, 64, pMode::glow);

		//------------------
		//hi



	}

	cmd(Scorpio, int quality)
	{
		reflect;

		int pillars_cnt = 2000 * 1000;
		int outerSpace_cnt = 6853 / in.quality;
		int galaxy_cnt = 182361 / in.quality;

		//hi
		RenderTarget::Set({ texture::pBuf,0 });
		RenderTarget::Clear({ 0,0,0,0 });


		ScorpBall({ pillars_cnt / 2,1,pMode::point,1390,925,111 });
		Nebula2({ pillars_cnt,1,pMode::point,1390,925,111 });
		//InsideNebula({ pillars_cnt , 1, pMode::point ,220,130,175 });
		//Islands({ pillars_cnt / 2,1,pMode::point,130,112,10 });
		//Waterfall({ pillars_cnt / 4,1,pMode::point,30,352,1100 });
		OuterSpace(outerSpace_cnt, 1, pMode::point);
		//		Galaxy({ galaxy_cnt,14,pMode::point,254,220,41 });

				//mid
		RenderTarget::Set({ texture::pBufMid,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		//ScorpBall({ pillars_cnt,1,pMode::point,1390,925,111 });
		//ScorpBall({ pillars_cnt,94,pMode::glow,1,10,5 });
		Nebula2({ pillars_cnt,94,pMode::glow,20,30,75 });
		//InsideNebula({ pillars_cnt , 134, pMode::glow ,40,16,10 });

		//low
		RenderTarget::Set({ texture::pBufLow,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		//Blob({ pillars_cnt,1394,pMode::glow,100,252,600 });
		OuterSpace(outerSpace_cnt, 64, pMode::glow);


	}

	cmd(Virgo, int quality)
	{
		reflect;

		int pillars_cnt = 2000 * 1000;
		int outerSpace_cnt = 6853 / in.quality;
		int galaxy_cnt = 182361 / in.quality;

		//hi
		RenderTarget::Set({ texture::pBuf,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		vrg({ pillars_cnt,1,pMode::point,1390,925,111 });
		OuterSpace(outerSpace_cnt, 1, pMode::point);
		//Galaxy({ galaxy_cnt,14,pMode::point,254,220,41 });

		//mid
		RenderTarget::Set({ texture::pBufMid,0 });
		RenderTarget::Clear({ 0,0,0,0 });
		vrg({ pillars_cnt,94,pMode::glow,20,30,75 });

		//low
		RenderTarget::Set({ texture::pBufLow,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		OuterSpace(outerSpace_cnt, 64, pMode::glow);


	}

	cmd(Aries, int quality)
	{
		reflect;

		int pillars_cnt = 2000 * 1000;
		int outerSpace_cnt = 6853 / in.quality;
		int galaxy_cnt = 182361 / in.quality;

		//hi
		RenderTarget::Set({ texture::pBuf,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		Rocks({ pillars_cnt,1,pMode::point,1390,925,111 });
		//InsideNebula({ pillars_cnt , 1, pMode::point ,220,130,175 });
		//Islands({ pillars_cnt / 2,1,pMode::point,130,112,10 });
		//Waterfall({ pillars_cnt / 4,1,pMode::point,30,352,1100 });
		OuterSpace(outerSpace_cnt, 1, pMode::point);
		//		Galaxy({ galaxy_cnt,14,pMode::point,254,220,41 });

				//mid
		RenderTarget::Set({ texture::pBufMid,0 });
		RenderTarget::Clear({ 0,0,0,0 });
		Rocks({ pillars_cnt,194,pMode::glow,20,30,75 });
		//InsideNebula({ pillars_cnt , 134, pMode::glow ,40,16,10 });

		//low
		RenderTarget::Set({ texture::pBufLow,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		//Blob({ pillars_cnt,1394,pMode::glow,100,252,600 });
		OuterSpace(outerSpace_cnt, 64, pMode::glow);


	}

	cmd(Twins, int quality)
	{
		reflect;

		int pillars_cnt = 2000 * 1000;
		int outerSpace_cnt = 6853 / in.quality;
		int galaxy_cnt = 182361 / in.quality;

		//hi
		RenderTarget::Set({ texture::pBuf,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		Transporter({ pillars_cnt,1,pMode::point,1390,925,111 });
		InsideNebula({ pillars_cnt , 1, pMode::point ,220,130,175 });
		//Islands({ pillars_cnt / 2,1,pMode::point,130,112,10 });
		//Waterfall({ pillars_cnt / 4,1,pMode::point,30,352,1100 });
		OuterSpace(outerSpace_cnt, 1, pMode::point);
		//		Galaxy({ galaxy_cnt,14,pMode::point,254,220,41 });

				//mid
		RenderTarget::Set({ texture::pBufMid,0 });
		RenderTarget::Clear({ 0,0,0,0 });
		Transporter({ pillars_cnt,194,pMode::glow,2,3,7 });
		InsideNebula({ pillars_cnt , 134, pMode::glow ,10,26,40 });

		//low
		RenderTarget::Set({ texture::pBufLow,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		//Blob({ pillars_cnt,1394,pMode::glow,100,252,600 });
		OuterSpace(outerSpace_cnt, 64, pMode::glow);


	}

	cmd(Fish, int quality)
	{
		reflect;

		int pillars_cnt = 3725470 / in.quality;
		int outerSpace_cnt = 6853 / in.quality;
		int galaxy_cnt = 182361 / in.quality;
		int galaxy_cnt2 = 2182361 / in.quality;

		//hi
		RenderTarget::Set({ texture::pBuf,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		//DoubleStar(pillars_cnt, 1, pMode::point);
		DoubleTwo({ pillars_cnt, 1, pMode::point,90,130,800 });
		//InsideNebula({ pillars_cnt / 2, 1, pMode::point ,100,200,600});
		OuterSpace(outerSpace_cnt, 1, pMode::point);

		//mid
		RenderTarget::Set({ texture::pBufMid,0 });
		RenderTarget::Clear({ 0,0,0,0 });
		DoubleTwo({ galaxy_cnt, 25, pMode::glow, 100, 200, 300 });

		//low
		RenderTarget::Set({ texture::pBufLow,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		DoubleTwo({ galaxy_cnt, 2, pMode::glow,20,40,160 });

		//InsideNebula({pillars_cnt / 2, 1394, pMode::glow, 100, 200, 600});
		OuterSpace(outerSpace_cnt, 64, pMode::glow);


	}

	cmd(Zenith, int quality)
	{
		reflect;

		int pillars_cnt = 3725470 / 2 / in.quality;
		int outerSpace_cnt = 6853 / in.quality;
		int galaxy_cnt = 182361 / in.quality;

		//hi
		RenderTarget::Set({ texture::pBuf,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		PillarsHand(pillars_cnt, 1, pMode::point);
		InsideNebula({ pillars_cnt, 1, pMode::point,100,200,600 });
		OuterSpace(outerSpace_cnt, 1, pMode::point);

		//mid
		RenderTarget::Set({ texture::pBufMid,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		//low
		RenderTarget::Set({ texture::pBufLow,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		PillarsHand(pillars_cnt, 1394 / 2, pMode::glow);
		InsideNebula({ pillars_cnt, 1394, pMode::glow ,100,200,600 });
		//	OuterSpace(outerSpace_cnt, 64, pMode::glow);


	}

	cmd(Saggitarius, int quality)
	{
		reflect;

		int pillars_cnt = 3725470 / in.quality;
		int outerSpace_cnt = 6853 / in.quality;
		int neutronStar_cnt = 279620 / in.quality;
		int galaxy_cnt = 182361 / in.quality;

		//hi
		RenderTarget::Set({ texture::pBuf,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		Pillars(pillars_cnt, 1, pMode::point);
		OuterSpace(outerSpace_cnt, 1, pMode::point);
		NeutronStar(neutronStar_cnt, 1, pMode::point);

		Galaxy({ galaxy_cnt, 14, pMode::point ,100,200,300 });

		//mid
		RenderTarget::Set({ texture::pBufMid,0 });
		RenderTarget::Clear({ 0,0,0,0 });


		Galaxy({ galaxy_cnt, 4, pMode::glow ,100,200,300 });

		//low
		RenderTarget::Set({ texture::pBufLow,0 });
		RenderTarget::Clear({ 0,0,0,0 });

		Pillars(pillars_cnt, 10394, pMode::glow);
		OuterSpace(outerSpace_cnt, 64, pMode::glow);
		//NeutronStar(1024 * 1024, 1, pMode::glow);
		//Galaxy(182361, 4, pMode::glow);


	}

	cmd(CalcNormals, texture srcGeomerty, texture targetNrml)
	{
		reflect;

		RenderTarget::Set({ in.targetNrml, 0 });

		vs::quad.set();

		ps::genNormals = {

			.textures = {
				.geo = in.srcGeomerty
			},

			.samplers = {
				.sam1Filter = filter::linear,
				.sam1AddressU = addr::wrap,
				.sam1AddressV = addr::wrap
			}
		};

		ps::genNormals.set();

		Drawer::NullDrawer({ 1, 1 });
		RenderTarget::GenerateMips({});



	}

	cmd(Calc, texture targetGeo, texture targetNrml)
	{
		reflect;

		BlendMode::Set({ blendmode::off, blendop::add });
		Culling::Set({ cullmode::off });
		RenderTarget::Set({ in.targetGeo,0 });
		DepthBuf::Mode({ depthmode::off });

		//pos
		vs::quad.set();
		ps::cat.set();
		Drawer::NullDrawer({ 1, 1 });
		RenderTarget::GenerateMips({});

		//normals
		CalcNormals({ in.targetGeo, in.targetNrml });


	}

}

#include "systems/starGenerationAdapter.h"
#include "systems/starGenerationSystem.h"
#include "systems/starGenerationTypes.h"
#include "systems/lineGenerationSystem.h"
#include "systems/lineGenerationAdapter.h"
namespace Object
{
	/*
	inline bool BuildGeminiLocation()
	{
		using StarGeneration::Star;

		const int starsCount = sizeof(gemini) / sizeof(float4);
		//const int starsCount = 11.0f;

		// Масштабируем координаты созвездия.
		const float geminiScale = 100.0f;

		std::vector<StarGeneration::Star> source = {
			{ { 0,0,0 },{ 1 } },
			{ { 100,0,0 },{ 2 } },
			{ { 200,0,50 },{} }

		};


		/*for (int i = 0; i < starsCount; i++)
		{
			source.push_back({
				{
					gemini[i].x * geminiScale,
					gemini[i].y * geminiScale,
					gemini[i].z
				},
				{}
				});
		}

		// Pollux Line (Right Branch)
		source[0].connections = { 1 };
		source[1].connections = { 2 };
		source[2].connections = { 3 };
		source[3].connections = { 4 };
		source[4].connections = { 5 };

		// Castor Line (Left Branch)
		source[6].connections = { 7 };
		source[7].connections = { 8 };
		source[8].connections = { 9 };
		source[9].connections = { 10 };
		source[10].connections = { 11 };

		// Connecting stars
		source[12].connections = { 13 };
		source[13].connections = { 14 };
		source[14].connections = { 15 };
		source[15].connections = { 16 };

		// Генерация положения звёзд
		std::vector<Star> stars;

		if (!StarGeneration::ScatterHeights(
			source,
			30.0f,
			1234,
			stars))
		{
			Log("Gemini: ScatterHeights failed\n");
			return false;
		}

		// Настройки генерации линий
		LineGeneration::Settings s;

		s.segmentCount = 6;
		s.gapCount = 2;

		s.gapLength = 6.0f;

		s.minSegmentLength = 12.0f;
		s.maxSegmentLength = 60.0f;

		s.overlap = 1.0f;
		s.endBend = 0.06f;

		s.samplesPerSegment = 17;
		s.seed = 1234;

		// Генерация соединений
		std::vector<LineGeneration::Connection> connections;

		if (!LineGeneration::GenerateConnections(stars, s, connections))
		{
			Log("Gemini: GenerateConnections failed\n");
			return false;
		}

		Log("Gemini: GenerateConnections OK\n");

		// Сбрасываем старые линии
		starLineList.lineCount = 0;

		// Добавляем линии
		if (!AppendConnections(connections))
		{
			Log("Gemini: AppendConnections failed\n");
			starLineList.lineCount = 0;
			return false;
		}

		Log("Gemini: AppendConnections OK\n");

		// Добавляем звёзды
		if (!AppendStars(stars, 7.0f))
		{
			Log("Gemini: AppendStars failed\n");
			starLineList.lineCount = 0;
			return false;
		}

		Log("Gemini: AppendStars OK\n");

		return true;
	}
	*/
	/*
	inline bool BuildGeminiLocation()
	{
		using namespace StarGeneration;

		// ===== ПАРАМЕТРЫ =====
		const float K = 0.8f;   // масштаб: пиксели картинки -> мир
		const float HEIGHT = 12.0f;  // разброс по высоте
		const unsigned SEED = 1234;
		// =====================

		struct PX { float x, y; };
		static const PX px[17] = {
			{ 178,258 },{ 294,101 },{ 761,783 },{ 926,556 },{ 730,434 },{ 1009,563 },
			{ 668,962 },{ 356,530 },{ 147,387 },{ 353,769 },{ 667,54 },{ 340,270 },
			{ 515,614 },{ 237,305 },{ 862,657 },{ 1130,531 },{ 491,195 }
		}; // звёзды 1..17

		static const int edges[][2] = {
			{ 2,17 },{ 11,17 },{ 12,17 },{ 17,5 },
			{ 1,14 },{ 14,12 },{ 9,14 },{ 14,8 },
			{ 8,13 },{ 13,3 },{ 8,10 },{ 10,7 },
			{ 5,4 },{ 4,6 },{ 6,16 },{ 5,15 }
		};

		std::vector<Star> source(17);
		for (int i = 0; i < 17; i++)
			source[i].position = { (px[i].x - 640.f) * K, 0.f, (640.f - px[i].y) * K };

		for (auto& e : edges)
			source[e[0] - 1].connections.push_back(e[1] - 1);

		std::vector<Star> stars;
		if (!ScatterHeights(source, HEIGHT, SEED, stars))
			return false;

		LineGeneration::Settings s;
		s.segmentCount = 2;
		s.gapCount = 1;      // один разрыв на связь
		s.gapLength = 4.0f;
		s.minSegmentLength = 4.0f;
		s.maxSegmentLength = 60.0f;
		s.overlap = 0.0f;
		s.endBend = 0.04f;
		s.samplesPerSegment = 17;
		s.seed = SEED;

		std::vector<LineGeneration::Connection> connections;
		if (!LineGeneration::GenerateConnections(stars, s, connections))
			return false;

		starLineList.lineCount = 0;
		if (!AppendConnections(connections)) { starLineList.lineCount = 0; return false; }
		if (!AppendStars(stars, 7.0f)) { starLineList.lineCount = 0; return false; }
		return true;
	}
	*/

	inline int firstStarLine = 0;
	inline const int START_STAR = 2;   // звезда #Start_star+1 с картинки для первого спавна выбирается
	//inline const int Queen_STAR = 14;

	inline float4 GetStarPos(int starIndex)
	{
		float4 p = starLineList.line[firstStarLine + starIndex].basePoint[0];
		p.w = 0;   // в w лежит радиус звезды, для позиции он не нужен
		return p;
	}
	inline void SetStarColor(int starIndex, float4 color)
	{
		starLineList.line[firstStarLine + starIndex].baseColor = color;
	}
	// Точка на пути между двумя звёздами (индексы 0-based).
	// t = 0 у звезды a, t = 1 у звезды b.
	inline float4 GetPathPointBetweenStars(int a, int b, float t = 0.5f, int* outLine = nullptr)
	{
		float4 pa = GetStarPos(a);
		float4 pb = GetStarPos(b);

		// ориентир: точка на прямой между звёздами
		float4 target = lerp3(pa, pb, t);

		float best = 1e30f;
		float4 bestPoint = target;
		int bestLine = -1;

	// firstStarLine: все линии до него это пути, дальше идут звёзды
	for (int i = 0; i < firstStarLine; i++)
	{
		const starline& line = starLineList.line[i];
		for (int j = line.startBendPoints; j < line.basePointCount - line.endBendPoints; j++)
		{
			float d = distance(line.basePoint[j], target);
			if (d < best)
			{
				best = d;
				bestPoint = line.basePoint[j];
				bestLine = i;
			}
		}
	}

		if (outLine) *outLine = bestLine;
		bestPoint.w = 0;
		return bestPoint;
	}

	struct GeminiProgression
	{
		float4 starPositions[17]{};
		LineGeneration::Settings parkourSettings;
		float4 bossCenter{};
		float bossRingRadius = 22.0f;
		int gateLineIndices[3] = { -1, -1, -1 }; // Индексы красных сфер-ворот
		bool seg2Unlocked = false;
		bool seg3Unlocked = false;
		bool seg4Unlocked = false;
	};

	inline GeminiProgression geminiState;

	inline void AddBridgeLine(float4 a, float4 b, float4 color)
	{
		LineGeneration::Settings bridgeSettings;
		bridgeSettings.segmentCount = 1;
		bridgeSettings.gapCount = 0;
		bridgeSettings.samplesPerSegment = 17;
		bridgeSettings.endBend = 0.02f;
		AppendLineSegments(a, b, bridgeSettings, color);

		const int idx = starLineList.lineCount - 1;
		if (idx >= 0)
		{
			smoothStarline(starLineList.line[idx]);
			BuildLineAABB(starLineList.line[idx]);
		}
	}

	inline void AddBossRing(float4 center, float radius, int segments = 40)
	{
		if (starLineList.lineCount >= static_cast<int>(std::size(starLineList.line)))
			return;

		auto& line = starLineList.line[starLineList.lineCount++];
		line.baseColor = float4{ 0.75f, 0.25f, 1.0f, 1.0f };
		line.basePointCount = line.pointCount = segments + 1;
		for (int i = 0; i <= segments; ++i)
		{
			const float angle = (6.28318531f * static_cast<float>(i)) / static_cast<float>(segments);
			const float4 pt = center + float4{ cosf(angle) * radius, 0.0f, sinf(angle) * radius, 0.0f };
			line.basePoint[i] = line.point[i] = pt;
			line.upVector[i] = float4{ 0.0f, 1.0f, 0.0f, 0.0f };
		}
		BuildLineAABB(line);
	}

	inline void UnlockSegment2()
	{
		if (geminiState.seg2Unlocked) return;
		geminiState.seg2Unlocked = true;
		if (geminiState.gateLineIndices[0] >= 0)
			starLineList.line[geminiState.gateLineIndices[0]].point[0].w = 0.0f;
		AddBridgeLine(geminiState.starPositions[13], geminiState.starPositions[11], float4{ 0.4f, 0.9f, 1.0f, 1.0f });
		Log("Gemini: Segment 2 (Combat) unlocked!\n");
	}

	inline void UnlockSegment3()
	{
		if (geminiState.seg3Unlocked) return;
		geminiState.seg3Unlocked = true;
		if (geminiState.gateLineIndices[1] >= 0)
			starLineList.line[geminiState.gateLineIndices[1]].point[0].w = 0.0f;
		AddBridgeLine(geminiState.starPositions[4], geminiState.starPositions[3], float4{ 0.4f, 1.0f, 0.6f, 1.0f });
		Log("Gemini: Segment 3 (Dialogue) unlocked!\n");
	}

	inline void UnlockSegment4()
	{
		if (geminiState.seg4Unlocked) return;
		geminiState.seg4Unlocked = true;
		if (geminiState.gateLineIndices[2] >= 0)
			starLineList.line[geminiState.gateLineIndices[2]].point[0].w = 0.0f;
		float4 dir = normalize(geminiState.bossCenter - geminiState.starPositions[5]);
		float4 ringEntry = geminiState.bossCenter - dir * geminiState.bossRingRadius;
		ringEntry.y = geminiState.bossCenter.y;
		AddBridgeLine(geminiState.starPositions[5], ringEntry, float4{ 0.8f, 0.3f, 1.0f, 1.0f });
		Log("Gemini: Segment 4 (Boss Ring) unlocked!\n");
	}

	// Generate the six pairs together so an editor change can replace only the
	// parkour rails without resetting the gates, bridges or the boss arena.
	inline bool AppendGeminiParkour(LineGeneration::Settings settings)
	{
		const int edges[][2] = { {3,13}, {13,8}, {8,14}, {8,10}, {10,7}, {14,9} };
		std::vector<LineGeneration::Connection> connections;
		connections.reserve(std::size(edges));
		for (const auto& edge : edges)
		{
			auto& connection = connections.emplace_back();
			connection.sourceStarIndex = edge[0] - 1;
			connection.targetStarIndex = edge[1] - 1;
			const auto& a = geminiState.starPositions[connection.sourceStarIndex];
			const auto& b = geminiState.starPositions[connection.targetStarIndex];
			++settings.seed;
			if (!LineGeneration::Generate({a.x, a.y, a.z}, {b.x, b.y, b.z}, settings, connection.segments))
				return false;
		}
		return AppendConnections(connections);
	}

	inline bool BuildGeminiLocation(float gapBendLength = 1.1f)
	{
		using namespace StarGeneration;

		const float K = 0.8f;
		const float HEIGHT = 12.0f;
		const unsigned SEED = 1234;

		struct P2 { float x, z; };
		static const P2 pos[17] = {
			{ -460.5f,  250.f },  // 1  (idx 0)
			{ -344.5f,  407.f },  // 2  (idx 1)
			{  122.5f, -275.f },  // 3  (idx 2) — СТАРТ
			{  287.5f,  -48.f },  // 4  (idx 3) — Сегмент 3
			{   91.5f,   74.f },  // 5  (idx 4) — Конец Сегмента 2 / Ворота 2->3
			{  370.5f,  -55.f },  // 6  (idx 5) — Куб диалога / Ворота 3->4
			{   29.5f, -454.f },  // 7  (idx 6) — Тупик 1
			{ -282.5f,  -22.f },  // 8  (idx 7) — Развилка Сегмента 1
			{ -491.5f,  121.f },  // 9  (idx 8) — Тупик 2
			{ -285.5f, -261.f },  // 10 (idx 9) — Тупик 1
			{   28.5f,  454.f },  // 11 (idx 10)
			{ -298.5f,  238.f },  // 12 (idx 11) — Начало Сегмента 2
			{ -123.5f, -106.f },  // 13 (idx 12) — Сегмент 1
			{ -401.5f,  203.f },  // 14 (idx 13) — Конец Сегмента 1 / Ворота 1->2
			{  223.5f, -149.f },  // 15 (idx 14)
			{  491.5f,  -23.f },  // 16 (idx 15) — Центр кольца босса
			{ -147.5f,  313.f }   // 17 (idx 16) — Сегмент 2
		};

		std::vector<Star> source(17);
		for (int i = 0; i < 17; i++)
			source[i].position = { pos[i].x * K, 0.f, pos[i].z * K };

		std::vector<Star> stars;
		if (!ScatterHeights(source, HEIGHT, SEED, stars))
			return false;

		geminiState = GeminiProgression{};
		for (int i = 0; i < 17; i++)
			geminiState.starPositions[i] = float4{ stars[i].position.x, stars[i].position.y, stars[i].position.z, 0.0f };

		geminiState.bossCenter = geminiState.starPositions[15]; // Звезда №16
		stars[15].position.y -= 10.0f; //чтобы звезда не перекрывала босса и жуков

		// Настройки для Сегмента 1: линии с разрывами для прыжков
		auto& parkourSettings = geminiState.parkourSettings;
		parkourSettings.segmentCount = 2;
		parkourSettings.gapCount = 1;
		parkourSettings.gapLength = 5.5f;
		parkourSettings.minSegmentLength = 4.0f;
		parkourSettings.maxSegmentLength = 200.0f;
		parkourSettings.overlap = 0.5f;
		parkourSettings.endBend = 0.04f;
		parkourSettings.samplesPerSegment = 17;
		parkourSettings.seed = SEED;
		parkourSettings.gapBend = 0.25f; // 45 degrees keeps the takeoff facing across the gap.
		parkourSettings.gapBendLength = gapBendLength;

		// Настройки для Сегментов 2 и 3: сплошные линии без разрывов для боя и диалога
		LineGeneration::Settings solidSettings = parkourSettings;
		solidSettings.segmentCount = 1;
		solidSettings.gapCount = 0;

		starLineList.lineCount = 0;

		// 1. СЕГМЕНТ 1: Старт (3) -> 13 -> 8 -> 14 + тупики (8->10->7 и 14->9)
		if (!AppendGeminiParkour(parkourSettings)) return false;

		// 2. СЕГМЕНТ 2: Боевая арена (12 -> 17 -> 5)
		const int seg2Edges[][2] = { {12,17}, {17,5} };
		for (auto& e : seg2Edges)
		{
			solidSettings.seed++;
			if (!AppendLineSegments(geminiState.starPositions[e[0] - 1], geminiState.starPositions[e[1] - 1], solidSettings, float4{ 1.0f, 0.85f, 0.7f, 1.0f }))
				return false;
		}

		// 3. СЕГМЕНТ 3: Путь к кубу диалога (4 -> 6)
		solidSettings.seed++;
		if (!AppendLineSegments(geminiState.starPositions[3], geminiState.starPositions[5], solidSettings, float4{ 0.7f, 1.0f, 0.85f, 1.0f }))
			return false;

		// 4. СЕГМЕНТ 4: Кольцо босса вокруг звезды №16 (индекс 15)
		AddBossRing(geminiState.bossCenter, geminiState.bossRingRadius, 40);

		// Звёзды (рендерятся как светящиеся сферы на узлах созвездия)
		firstStarLine = starLineList.lineCount;
		if (!AppendStars(stars, 7.0f)) { starLineList.lineCount = 0; return false; }

		SetStarColor(2, float4{ 0.2f, 1.0f, 0.5f, 1.0f });   // Звезда №3: Старт (зелёная)
		SetStarColor(13, float4{ 0.2f, 0.8f, 1.0f, 1.0f });  // Звезда №14: Ворота 1->2 (голубая)
		SetStarColor(4, float4{ 1.0f, 0.6f, 0.2f, 1.0f });   // Звезда №5: Ворота 2->3 (оранжевая)
		SetStarColor(5, float4{ 0.3f, 1.0f, 0.8f, 1.0f });   // Звезда №6: Диалог / Ворота 3->4 (бирюзовая)
		SetStarColor(15, float4{ 0.7f, 0.1f, 1.0f, 1.0f });  // Звезда №16: Центр босса (фиолетовая)

		const int gateStars[3] = { 13, 4, 5 }; // Звёзды №14, №5, №6
		for (int g = 0; g < 3; ++g)
		{
			if (starLineList.lineCount < static_cast<int>(std::size(starLineList.line)))
			{
				const int idx = starLineList.lineCount++;
				geminiState.gateLineIndices[g] = idx;
				float4 p = geminiState.starPositions[gateStars[g]];
				p.w = 10.5f; // Радиус больше самой звезды (7.0f), чтобы красный барьер был чётко виден
				starLineList.line[idx].baseColor = float4{ 1.8f, 0.05f, 0.05f, 1.0f };
				starLineList.line[idx].basePoint[0] = starLineList.line[idx].point[0] = p;
				starLineList.line[idx].basePointCount = starLineList.line[idx].pointCount = 1;
				BuildLineAABB(starLineList.line[idx]);
			}
		}

		return true;
	}


	/*
	inline bool BuildGeminiLocation()
	{
		using namespace StarGeneration;

		// ===== ПАРАМЕТРЫ =====
		const float K = 0.8f;    // масштаб: единицы картинки -> мир
		const float HEIGHT = 12.0f;   // разброс по высоте (Y)
		const unsigned SEED = 1234;
		// =====================

		// Центрированные координаты (x, z). Центр созвездия = (0, 0).
		struct P2 { float x, z; };
		static const P2 pos[17] = {
			{ -460.5f,  250.f },  // 1
			{ -344.5f,  407.f },  // 2
			{ 122.5f, -275.f },  // 3  (СТАРТ)
			{ 287.5f,  -48.f },  // 4
			{ 91.5f,   74.f },  // 5
			{ 370.5f,  -55.f },  // 6
			{ 29.5f, -454.f },  // 7
			{ -282.5f,  -22.f },  // 8
			{ -491.5f,  121.f },  // 9
			{ -285.5f, -261.f },  // 10
			{ 28.5f,  454.f },  // 11
			{ -298.5f,  238.f },  // 12
			{ -123.5f, -106.f },  // 13
			{ -401.5f,  203.f },  // 14
			{ 223.5f, -149.f },  // 15
			{ 491.5f,  -23.f },  // 16
			{ -147.5f,  313.f }   // 17
		};

		static const int edges[][2] = {
			{ 2,17 },{ 11,17 },{ 12,17 },{ 17,5 },
			{ 1,14 },{ 14,12 },{ 9,14 },{ 14,8 },
			{ 8,13 },{ 13,3 },{ 8,10 },{ 10,7 },
			{ 5,4 },{ 4,6 },{ 6,16 },{ 5,15 },{ 3,15 }
		};

		std::vector<Star> source(17);
		for (int i = 0; i < 17; i++)
			source[i].position = { pos[i].x * K, 0.f, pos[i].z * K };

		for (auto& e : edges)
			source[e[0] - 1].connections.push_back(e[1] - 1);

		std::vector<Star> stars;
		if (!ScatterHeights(source, HEIGHT, SEED, stars))
			return false;

	LineGeneration::Settings s;
	s.segmentCount = 2;
	s.gapCount = 1;       // один разрыв на связь
	s.gapLength = 6.0f;
	s.minSegmentLength = 4.0f;
	s.maxSegmentLength = 200.0f;  // с запасом под самые длинные связи
	s.gapOverlap = 3.0f;
	s.gapLateralSeparation = 2.0f;
	s.endBend = 0.04f;
	s.gapBend = 0.25f;
	s.samplesPerSegment = 17;
	s.seed = SEED;

		std::vector<LineGeneration::Connection> connections;
		if (!LineGeneration::GenerateConnections(stars, s, connections))
			return false;

		starLineList.lineCount = 0;
		if (!AppendConnections(connections)) { starLineList.lineCount = 0; return false; }

		firstStarLine = starLineList.lineCount;
		if (!AppendStars(stars, 7.0f)) { starLineList.lineCount = 0; return false; }
		SetStarColor(14, float4{ 0.6f, 0.1f, 1.0f, 1.0f });   // звезда №15, фиолетовая

		return true;

	}
	*/

	cmd(GenerateLocation, int gapBendLength)
	{
		reflect;
		const float length = (std::max)(in.gapBendLength, 0) / 100.0f;
		static bool ready = false;
		static bool attempted = false;

		if (!attempted)
		{
			attempted = true;
			ready = BuildGeminiLocation(length);

			if (!ready)
			{
				Log("GenerateLocation: BuildGeminiLocation failed\n");
				return;
			}

			for (int j = 0; j < starLineList.lineCount; j++)
			{
				smoothStarline(starLineList.line[j]);
				BuildLineAABB(starLineList.line[j]);
			}

			Log("GenerateLocation: Gemini world generated\n");
		}
#if EditMode
		else if (ready && length != geminiState.parkourSettings.gapBendLength)
		{
			auto settings = geminiState.parkourSettings;
			settings.gapBendLength = length;
			const int lineCount = starLineList.lineCount;
			const int savedLine = currentLine, savedPoint = currentPoint;
			starLineList.lineCount = 0;
			if (AppendGeminiParkour(settings)) geminiState.parkourSettings = settings;
			starLineList.lineCount = lineCount;
			currentLine = savedLine;
			currentPoint = savedPoint;
		}
#endif
	}



	void initPatches(float pathTime)
	{
		currentLine = -1;

		// Hundredths of a world unit. Zero restores automatic length.
		GenerateLocation({ .gapBendLength = 110 });
	}
}

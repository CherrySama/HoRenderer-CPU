/*
	Created by Yinghao He on 2025-05-15
*/
#pragma once

#include "Shader.hpp"

// Fullscreen textured quad pass to the default framebuffer.
class RenderPass {
public:
	unsigned int vao = 0;
	unsigned int vbo = 0;
	Shader m_shader;
	int width = 0;
	int height = 0;

	~RenderPass();
	bool BindData();
	bool ShaderConfig(const char* vertexPath, const char* fragmentPath, const char* geometryPath = nullptr);
	void Clean();
	void Draw(unsigned int texture);
};

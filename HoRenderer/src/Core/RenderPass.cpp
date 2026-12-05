/*
	Created by Yinghao He on 2025-05-15
*/
#include "RenderPass.hpp"

RenderPass::~RenderPass()
{
	Clean();
}

bool RenderPass::BindData()
{
	constexpr float quadVertices[] = {
		// positions       // texCoords
		-1.0f, -1.0f,      0.0f, 1.0f,
		 1.0f, -1.0f,      1.0f, 1.0f,
		-1.0f,  1.0f,      0.0f, 0.0f,

		 1.0f, -1.0f,      1.0f, 1.0f,
		 1.0f,  1.0f,      1.0f, 0.0f,
		-1.0f,  1.0f,      0.0f, 0.0f
	};

	glGenVertexArrays(1, &vao);
	glGenBuffers(1, &vbo);
	glBindVertexArray(vao);
	glBindBuffer(GL_ARRAY_BUFFER, vbo);
	glBufferData(GL_ARRAY_BUFFER, sizeof(quadVertices), quadVertices, GL_STATIC_DRAW);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)0);
	glEnableVertexAttribArray(1);
	glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)(2 * sizeof(float)));
	glBindVertexArray(0);

	m_shader.Use();
	m_shader.SetInt("texPass0", 0);
	m_shader.UnUse();
	return vao != 0 && vbo != 0;
}

bool RenderPass::ShaderConfig(const char* vertexPath, const char* fragmentPath, const char* geometryPath)
{
	return m_shader.ShaderConfig(vertexPath, fragmentPath, geometryPath);
}

void RenderPass::Clean()
{
	if (vao != 0) {
		glDeleteVertexArrays(1, &vao);
		vao = 0;
	}
	if (vbo != 0) {
		glDeleteBuffers(1, &vbo);
		vbo = 0;
	}
	m_shader.Clean();
}

void RenderPass::Draw(unsigned int texture)
{
	glUseProgram(m_shader.GetID());
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, texture);
	glViewport(0, 0, width, height);
	glClear(GL_COLOR_BUFFER_BIT);

	glBindVertexArray(vao);
	glDrawArrays(GL_TRIANGLES, 0, 6);
	glBindVertexArray(0);
	glUseProgram(0);
}

/*
    Created by Yinghao He on 2025-05-30
*/
#pragma once

#include "Util.hpp"
#include <functional>

enum class TextureType {
    SOLIDCOLOR,
    IMAGE,
    HDR,
    SCALED,
    DERIVED
};

class Texture {
public:
    Texture(TextureType type) : tex_type(type) {}
    virtual ~Texture() = default;
    virtual Vector3f GetColor(float u, float v) const = 0;
    TextureType GetType() const { return tex_type; }

private:
    TextureType tex_type;
};

class SolidTexture : public Texture {
public:
    SolidTexture(const Vector3f& c) : Texture(TextureType::SOLIDCOLOR), color(c) {}
    Vector3f GetColor(float u, float v) const override;
    
private:
    Vector3f color;
};

// Multiply after the source texture's decoding (e.g. sRGB -> linear).
class ScaledTexture : public Texture {
public:
    ScaledTexture(std::shared_ptr<Texture> source, const Vector3f& scale)
        : Texture(TextureType::SCALED), source(std::move(source)), scale(scale) {
        if (!this->source) throw std::invalid_argument("ScaledTexture requires a source");
    }
    Vector3f GetColor(float u, float v) const override { return scale * source->GetColor(u, v); }
private:
    std::shared_ptr<Texture> source;
    Vector3f scale;
};

// Repeats a source texture with per-axis UV scale and offset.
class TiledTexture : public Texture {
public:
    TiledTexture(std::shared_ptr<Texture> source, const Vector2f& uv_scale, const Vector2f& uv_offset = Vector2f(0.0f))
        : Texture(TextureType::DERIVED), source(std::move(source)), scale(uv_scale), offset(uv_offset) {
        if (!this->source) throw std::invalid_argument("TiledTexture requires a source");
    }
    Vector3f GetColor(float u, float v) const override
    {
        return source->GetColor(u * scale.x + offset.x, v * scale.y + offset.y);
    }
private:
    std::shared_ptr<Texture> source;
    Vector2f scale;
    Vector2f offset;
};

// Procedural UV-evaluated texture (e.g. fBm puddles, domain-warped thin-film oil thickness, asphalt normals).
class ProceduralTexture : public Texture {
public:
    using EvalFn = std::function<Vector3f(float, float)>;
    explicit ProceduralTexture(EvalFn fn)
        : Texture(TextureType::DERIVED), eval(std::move(fn)) {
        if (!eval) throw std::invalid_argument("ProceduralTexture requires a callable");
    }
    Vector3f GetColor(float u, float v) const override { return eval(u, v); }
private:
    EvalFn eval;
};

class ImageTexture : public Texture {
public:
    enum class Encoding { SRGB, Linear };
    // Color maps default to sRGB. Roughness, metallic and normal maps are Linear.
    ImageTexture(const std::string &filepath, Encoding encoding = Encoding::SRGB);
    Vector3f GetColor(float u, float v) const override;
    bool IsLoaded() const { return load_success; }

private:
    int width, height, channels;
    std::unique_ptr<unsigned char[]> image_data;
    bool load_success;
    Encoding encoding;

    bool LoadImage(const std::string &filepath);
};

class HDRTexture : public Texture {
public:
    HDRTexture(const std::string &filepath);
    Vector3f GetColor(float u, float v) const override;
    int getWidth() const { return width; }
    int getHeight() const { return height; }

private:
    int width, height, channels;
    std::unique_ptr<float[]> hdr_data;
    bool load_success;

    bool LoadHDR(const std::string &filepath);
};

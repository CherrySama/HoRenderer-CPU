/*
    Created by Yinghao He on 2025-05-16
*/
#pragma once

#include <string>

class FileManager {
public:
    static const FileManager& Instance();

    std::string getShaderPath(const std::string& filename) const;
    std::string getTexturePath(const std::string& filename) const;
    std::string getModelPath(const std::string& filename) const;
    std::string getEnvBGPath(const std::string& filename) const;
    std::string getOutputPath(const std::string& filename) const;

private:
    FileManager();
    std::string projectRoot;
};

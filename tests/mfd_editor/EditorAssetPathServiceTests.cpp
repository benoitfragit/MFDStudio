/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */

/**
 * @file
 * @brief Unit tests validating editor asset path defaults.
 */

#include "EditorAssetPathService.h"

#include <chrono>
#include <filesystem>
#include <string>

#include <gtest/gtest.h>

namespace
{
class ScopedTempDir
{
public:
    ScopedTempDir()
    {
        const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = std::filesystem::temp_directory_path() /
                std::filesystem::path("mfd_editor_asset_path_tests_" + std::to_string(ticks));
        std::filesystem::create_directories(path_);
    }

    ~ScopedTempDir()
    {
        std::error_code error;
        std::filesystem::remove_all(path_, error);
    }

    [[nodiscard]] const std::filesystem::path& Path() const noexcept
    {
        return path_;
    }

private:
    std::filesystem::path path_;
};

/** @brief Lexical test for a drive or filesystem root, which a global rename must never scan. */
bool IsFilesystemRoot(const std::filesystem::path& directory)
{
    return !directory.empty() && directory == directory.root_path();
}
} // namespace

TEST(EditorAssetPathServiceTests, ConfiguredAssetDirectoryStripsLeadingAssetRootPrefix)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "authored_assets";

    const editor::EditorAssetPathService service(assetRoot);

    EXPECT_TRUE(service.HasConfiguredAssetDirectory());
    EXPECT_EQ(service.DefaultAssetPath("examples/demo/assets/windows/new_window.json"),
              (assetRoot / "windows" / "new_window.json").lexically_normal());
    EXPECT_EQ(service.DefaultAssetPath("examples/demo/assets/reticles"),
              (assetRoot / "reticles").lexically_normal());
}

TEST(EditorAssetPathServiceTests, DefaultSiblingAssetFileUsesConfiguredAssetDirectoryWithoutAnchor)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const editor::EditorAssetPathService service(assetRoot);

    EXPECT_EQ(service.DefaultSiblingAssetFile({}, "pages", "radar.json"),
              (assetRoot / "pages" / "radar.json").lexically_normal());
}

TEST(EditorAssetPathServiceTests, CurrentPageImportTargetFolderUsesExistingPageFolderWhenConsistent)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "assets";
    const std::filesystem::path pageFolder = assetRoot / "pages";

    editor::EditorFileLayout files;
    files.pageFiles.push_back(pageFolder / "page1.json");
    files.pageFiles.push_back(pageFolder / "page2.json");

    const editor::EditorAssetPathService service(assetRoot);

    EXPECT_EQ(service.CurrentPageImportTargetFolder(assetRoot / "windows" / "window.json", files),
              pageFolder.lexically_normal());
}

TEST(EditorAssetPathServiceTests, CurrentPageImportTargetFolderFallsBackToConfiguredPagesFolder)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetRoot = tempDir.Path() / "authored";
    const editor::EditorAssetPathService service(assetRoot);

    EXPECT_EQ(service.CurrentPageImportTargetFolder({}, {}),
              (assetRoot / "pages").lexically_normal());
}

TEST(EditorAssetPathServiceTests, JsonFileNameOrFallbackAddsJsonExtension)
{
    EXPECT_EQ(editor::EditorAssetPathService::JsonFileNameOrFallback("radar", "fallback.json"),
              std::filesystem::path("radar.json"));
    EXPECT_EQ(editor::EditorAssetPathService::JsonFileNameOrFallback(std::filesystem::path {}, "fallback.json"),
              std::filesystem::path("fallback.json"));
}

TEST(EditorAssetPathServiceTests, ExecStagingPathDetectionIsCaseInsensitive)
{
    const std::filesystem::path stagedPath =
        std::filesystem::path("build") / "_exec" / "assets" / "windows" / "demo.json";

    EXPECT_TRUE(editor::EditorAssetPathService::IsExecStagingPath(stagedPath));
    EXPECT_FALSE(editor::EditorAssetPathService::IsExecStagingPath("examples/demo/assets/windows/demo.json"));
}

TEST(EditorAssetPathServiceTests, RenameScanRootUsesWindowAuthoringTreeWithoutAssetsFolder)
{
    ScopedTempDir tempDir;
    const std::filesystem::path projectRoot = tempDir.Path() / "my_mfd";
    const std::filesystem::path windowFile = projectRoot / "windows" / "main.json";
    const std::filesystem::path pageFile = projectRoot / "pages" / "radar.json";
    const std::filesystem::path templateFile = projectRoot / "reticles" / "cross.json";

    const editor::EditorAssetPathService service;

    EXPECT_EQ(service.ResolveRenameScanRoot(pageFile, windowFile),
              std::filesystem::absolute(projectRoot).lexically_normal());
    EXPECT_EQ(service.ResolveRenameScanRoot(templateFile, windowFile),
              std::filesystem::absolute(projectRoot).lexically_normal());
}

TEST(EditorAssetPathServiceTests, RenameScanRootUsesWindowFolderWhenItIsNotNamedWindows)
{
    ScopedTempDir tempDir;
    const std::filesystem::path projectRoot = tempDir.Path() / "flat_project";
    const std::filesystem::path windowFile = projectRoot / "cockpit.json";
    const std::filesystem::path pageFile = projectRoot / "pages" / "radar.json";

    const editor::EditorAssetPathService service;

    EXPECT_EQ(service.ResolveRenameScanRoot(pageFile, windowFile),
              std::filesystem::absolute(projectRoot).lexically_normal());
}

TEST(EditorAssetPathServiceTests, RenameScanRootKeepsAssetsAncestorAndConfiguredRootPriority)
{
    ScopedTempDir tempDir;
    const std::filesystem::path assetsRoot = tempDir.Path() / "project" / "assets";
    const std::filesystem::path configuredRoot = tempDir.Path() / "configured";
    const std::filesystem::path windowFile = tempDir.Path() / "elsewhere" / "windows" / "main.json";

    const editor::EditorAssetPathService service(configuredRoot);

    EXPECT_EQ(service.ResolveRenameScanRoot(assetsRoot / "pages" / "radar.json", windowFile),
              std::filesystem::absolute(assetsRoot).lexically_normal());
    EXPECT_EQ(service.ResolveRenameScanRoot(configuredRoot / "pages" / "radar.json", windowFile),
              std::filesystem::absolute(configuredRoot).lexically_normal());
}

TEST(EditorAssetPathServiceTests, RenameScanRootDoesNotAdoptUnrelatedWindowTree)
{
    ScopedTempDir tempDir;
    const std::filesystem::path windowFile = tempDir.Path() / "project_a" / "windows" / "main.json";
    const std::filesystem::path foreignPage = tempDir.Path() / "project_b" / "pages" / "radar.json";

    const editor::EditorAssetPathService service;

    EXPECT_EQ(service.ResolveRenameScanRoot(foreignPage, windowFile), service.ResolveAssetRootForPath(foreignPage));
}

TEST(EditorAssetPathServiceTests, RenameScanRootNeverUsesTheFilesystemRootHoldingTheWindow)
{
    // Lexical paths only: nothing is created at the filesystem root.
    const std::filesystem::path windowFile = "/main.json";
    const std::filesystem::path pageFile = "/pages/radar.json";

    const editor::EditorAssetPathService service;
    const std::filesystem::path scanRoot = service.ResolveRenameScanRoot(pageFile, windowFile);

    EXPECT_FALSE(IsFilesystemRoot(scanRoot)) << scanRoot.string();
    EXPECT_EQ(scanRoot, service.ResolveAssetRootForPath(pageFile));
}

TEST(EditorAssetPathServiceTests, RenameScanRootNeverUsesTheFilesystemRootAboveAWindowsFolder)
{
    const std::filesystem::path windowFile = "/windows/main.json";
    const std::filesystem::path pageFile = "/pages/radar.json";
    const std::filesystem::path templateFile = "/reticles/cross.json";

    const editor::EditorAssetPathService service;

    for (const std::filesystem::path& authoredFile : {pageFile, templateFile, windowFile})
    {
        const std::filesystem::path scanRoot = service.ResolveRenameScanRoot(authoredFile, windowFile);
        EXPECT_FALSE(IsFilesystemRoot(scanRoot)) << authoredFile.string() << " -> " << scanRoot.string();
        EXPECT_EQ(scanRoot, service.ResolveAssetRootForPath(authoredFile));
    }
}

TEST(EditorAssetPathServiceTests, RenameScanRootNeverUsesADriveRoot)
{
    // On Windows these name the root of drive X; elsewhere they are ordinary relative paths. The
    // property holds for both grammars: the scanned tree is never a root.
    const editor::EditorAssetPathService service;

    for (const char* windowFile : {"X:/main.json", "X:/windows/main.json", "X:/Windows/main.json"})
    {
        const std::filesystem::path scanRoot = service.ResolveRenameScanRoot("X:/pages/radar.json", windowFile);
        EXPECT_FALSE(IsFilesystemRoot(scanRoot)) << windowFile << " -> " << scanRoot.string();
    }
}

TEST(EditorAssetPathServiceTests, RenameScanRootSkipsAConfiguredAssetDirectoryThatIsAFilesystemRoot)
{
    ScopedTempDir tempDir;
    const std::filesystem::path projectRoot = tempDir.Path() / "my_mfd";
    const std::filesystem::path windowFile = projectRoot / "windows" / "main.json";
    const std::filesystem::path pageFile = projectRoot / "pages" / "radar.json";

    const editor::EditorAssetPathService service("/");
    ASSERT_TRUE(IsFilesystemRoot(service.ConfiguredAssetDirectory()));

    // The window authoring tree is the next rule, and it is a real folder.
    EXPECT_EQ(service.ResolveRenameScanRoot(pageFile, windowFile),
              std::filesystem::absolute(projectRoot).lexically_normal());
    // With no other candidate the rename gets no tree to scan rather than the whole filesystem.
    EXPECT_TRUE(service.ResolveRenameScanRoot("/pages/radar.json", "/windows/main.json").empty());
    EXPECT_TRUE(service.ResolveRenameScanRoot({}, windowFile).empty());
}

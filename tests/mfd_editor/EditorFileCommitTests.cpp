/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#include "internal/EditorFileCommit.h"
#include "EditorDocumentSerializer.h"
#include <gtest/gtest.h>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace
{
using editor::internal::AssetFileWrite;
using editor::internal::CommitAssetFiles;
using editor::internal::FileCommitPoint;
using editor::internal::WriteRecoveryFile;

class EditorFileCommitTests : public testing::Test
{
protected:
    void SetUp() override
    {
        root = std::filesystem::temp_directory_path() /
               ("mfd_file_commit_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directory(root);
    }
    void TearDown() override
    {
        std::error_code error;
        std::filesystem::remove_all(root, error);
    }
    static void Write(const std::filesystem::path& path, const std::string& content)
    {
        std::ofstream stream(path, std::ios::binary);
        stream.exceptions(std::ios::failbit | std::ios::badbit);
        stream << content;
        stream.close();
    }
    static std::string Read(const std::filesystem::path& path)
    {
        std::ifstream stream(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
    }
    std::filesystem::path root;
};

/** @brief Fault injection: the transaction fails once every file is staged and its revision computed. */
void FailAtPromotion(const FileCommitPoint point, const std::filesystem::path&)
{
    if (point == FileCommitPoint::Promote)
    {
        throw std::runtime_error("injected failure");
    }
}

TEST_F(EditorFileCommitTests, FailedTransactionDoesNotPublishNewRevisions)
{
    const auto file = root / "page.json";
    Write(file, "old");

    // An empty map shows a revision published before the transaction is known to have succeeded.
    mfd::AssetFileRevisions published;
    EXPECT_THROW(CommitAssetFiles({{file, "new"}}, {}, FailAtPromotion, &published), std::runtime_error);
    EXPECT_TRUE(published.empty());

    // Revisions the caller already holds are left exactly as they were.
    const auto revision = mfd::MakeAssetFileRevision("old", std::filesystem::last_write_time(file));
    mfd::AssetFileRevisions known {{file, revision}};
    EXPECT_THROW(CommitAssetFiles({{file, "new"}}, {}, FailAtPromotion, &known), std::runtime_error);
    ASSERT_EQ(known.size(), 1U);
    EXPECT_EQ(known.at(file).fingerprint, revision.fingerprint);
    EXPECT_EQ(known.at(file).writeTime, revision.writeTime);
    EXPECT_EQ(Read(file), "old");
}

TEST_F(EditorFileCommitTests, EveryHandledFailureRestoresBytesAndRemovesNewFiles)
{
    const auto first = root / "page.json";
    const auto second = root / "window.json";
    const auto created = root / "renamed.json";
    const auto obsolete = root / "old.json";
    const std::vector<AssetFileWrite> writes {{first, "new page"}, {created, "new template", false}, {second, "new window"}};
    for (const auto point : {FileCommitPoint::Stage, FileCommitPoint::Write, FileCommitPoint::Flush,
                            FileCommitPoint::Close, FileCommitPoint::Verify, FileCommitPoint::Backup, FileCommitPoint::Promote,
                            FileCommitPoint::Delete})
    {
        Write(first, "original page\r\n");
        Write(second, "original window\n");
        Write(obsolete, "original template");
        EXPECT_THROW(CommitAssetFiles(writes, {obsolete},
            [point, second, obsolete](const FileCommitPoint reached, const std::filesystem::path& path)
            {
                if (reached == point && (path == second || path == obsolete))
                {
                    throw std::runtime_error("injected I/O failure");
                }
            }), std::runtime_error);
        EXPECT_EQ(Read(first), "original page\r\n");
        EXPECT_EQ(Read(second), "original window\n");
        EXPECT_EQ(Read(obsolete), "original template");
        EXPECT_FALSE(std::filesystem::exists(created));
        EXPECT_EQ(std::distance(std::filesystem::directory_iterator(root), std::filesystem::directory_iterator()), 3);
    }
}

TEST_F(EditorFileCommitTests, FailedRollbackReportsAndPreservesOriginalBackup)
{
    const auto first = root / "page.json";
    const auto second = root / "window.json";
    Write(first, "original page");
    Write(second, "original window");
    try
    {
        CommitAssetFiles({{first, "new page"}, {second, "new window"}}, {},
            [first, second](const FileCommitPoint point, const std::filesystem::path& path)
            {
                if ((point == FileCommitPoint::Promote && path == second) ||
                    (point == FileCommitPoint::Rollback && path == first))
                {
                    throw std::runtime_error("injected failure");
                }
            });
        FAIL() << "Expected failed promotion and rollback";
    }
    catch (const std::runtime_error& error)
    {
        EXPECT_NE(std::string(error.what()).find("Rollback failed"), std::string::npos);
        EXPECT_NE(std::string(error.what()).find("retained backup:"), std::string::npos);
    }
    bool foundBackup = false;
    for (const auto& entry : std::filesystem::directory_iterator(root))
    {
        if (entry.path().filename().string().find(".mfd_backup_") != std::string::npos)
        {
            EXPECT_EQ(Read(entry.path()), "original page");
            foundBackup = true;
        }
    }
    EXPECT_TRUE(foundBackup);
    EXPECT_EQ(Read(second), "original window");
}

TEST_F(EditorFileCommitTests, SuccessAcrossDirectoriesAndDeletionRollback)
{
    std::filesystem::create_directory(root / "pages");
    const auto page = root / "pages" / "page.json";
    const auto old = root / "old.json";
    const auto other = root / "other.json";
    Write(old, "old");
    Write(other, "other");
    EXPECT_THROW(CommitAssetFiles({{page, "page", false}}, {old, other},
        [other](const FileCommitPoint point, const std::filesystem::path& path)
        {
            if (point == FileCommitPoint::Delete && path == other)
            {
                throw std::runtime_error("second deletion failed");
            }
        }), std::runtime_error);
    EXPECT_EQ(Read(old), "old");
    EXPECT_EQ(Read(other), "other");
    EXPECT_FALSE(std::filesystem::exists(page));
    EXPECT_NO_THROW(CommitAssetFiles({{page, "page", false}}, {old, other}));
    EXPECT_EQ(Read(page), "page");
    EXPECT_FALSE(std::filesystem::exists(old));
    EXPECT_FALSE(std::filesystem::exists(other));
}

TEST_F(EditorFileCommitTests, RejectsCollisionsMissingParentsAndExistingNewTargets)
{
    const auto target = root / "asset.json";
    Write(target, "original");
    EXPECT_THROW(CommitAssetFiles({{target, "new", false}}, {}), std::runtime_error);
    EXPECT_THROW(CommitAssetFiles({{target, "first"}, {target, "second"}}, {}), std::runtime_error);
    EXPECT_THROW(CommitAssetFiles({{target, "first"}}, {target}), std::runtime_error);
    EXPECT_THROW(CommitAssetFiles({{target, "first"}, {root / "missing" / "asset.json", "new"}}, {}), std::exception);
    EXPECT_EQ(Read(target), "original");
}

TEST_F(EditorFileCommitTests, RecoveryFailuresPreserveCommittedSnapshotAndIgnoreInterruptedStaging)
{
    const auto target = root / "recovery.json";
    Write(target, "previous valid snapshot");
    Write(root / "recovery.json.mfd_tmp_interrupted", "incomplete bytes");
    for (const auto point : {FileCommitPoint::Stage, FileCommitPoint::Write, FileCommitPoint::Flush,
                            FileCommitPoint::Close, FileCommitPoint::Verify, FileCommitPoint::Promote})
    {
        EXPECT_THROW(WriteRecoveryFile(target, "next snapshot",
            [point](const FileCommitPoint reached, const std::filesystem::path&)
            {
                if (point == reached)
                {
                    throw std::runtime_error("injected recovery failure");
                }
            }), std::runtime_error);
        EXPECT_EQ(Read(target), "previous valid snapshot");
        EXPECT_EQ(std::distance(std::filesystem::directory_iterator(root), std::filesystem::directory_iterator()), 2);
    }
    WriteRecoveryFile(target, "next valid snapshot");
    EXPECT_EQ(Read(target), "next valid snapshot");
}

TEST_F(EditorFileCommitTests, ReadOnlyDestinationPreservesSnapshotAndEarlierAssets)
{
    const auto first = root / "page.json";
    const auto locked = root / "window.json";
    Write(first, "page");
    Write(locked, "window");
    std::filesystem::permissions(locked, std::filesystem::perms::owner_read,
                                 std::filesystem::perm_options::replace);
#if defined(_WIN32)
    EXPECT_THROW(CommitAssetFiles({{first, "changed page"}, {locked, "changed window"}}, {}), std::exception);
    EXPECT_THROW(WriteRecoveryFile(locked, "changed recovery"), std::exception);
    EXPECT_EQ(Read(first), "page");
    EXPECT_EQ(Read(locked), "window");
#endif
    std::filesystem::permissions(locked, std::filesystem::perms::owner_write,
                                 std::filesystem::perm_options::add);
}
}

TEST_F(EditorFileCommitTests, TruncatedStagingIsDetectedBeforeRecoveryReplacement)
{
    const auto target = root / "recovery.json";
    Write(target, "previous snapshot");
    EXPECT_THROW(WriteRecoveryFile(target, "complete next snapshot",
        [this](const FileCommitPoint point, const std::filesystem::path&)
        {
            if (point == FileCommitPoint::Verify)
            {
                for (const auto& entry : std::filesystem::directory_iterator(root))
                {
                    if (entry.path().filename().string().find(".mfd_tmp_") != std::string::npos)
                    {
                        std::filesystem::resize_file(entry.path(), 2);
                    }
                }
            }
        }), std::exception);
    EXPECT_EQ(Read(target), "previous snapshot");
}

TEST_F(EditorFileCommitTests, SerializedSnapshotStillRestoresThroughExistingReader)
{
    mfd::LoadedWindowConfiguration loaded;
    loaded.window.sourceFile = root / "window.json";
    loaded.window.title = "Recovery";
    loaded.window.width = 800;
    loaded.window.height = 600;
    loaded.window.reticleLibraryFolder = root / "reticles";
    editor::EditorFileLayout layout;
    const auto target = root / "recovery.json";
    const auto bundle = editor::SerializeRecoveryBundleToJsonString(loaded, layout);
    WriteRecoveryFile(target, bundle);
    std::filesystem::path restored;
    std::string error;
    EXPECT_TRUE(editor::RestoreRecoveryBundle(Read(target), root, restored, &error)) << error;
    EXPECT_EQ(restored, loaded.window.sourceFile);
    loaded.window.title = std::string(1, static_cast<char>(0xFF)); // Invalid UTF-8 fails JSON serialization.
    EXPECT_THROW(WriteRecoveryFile(target, editor::SerializeRecoveryBundleToJsonString(loaded, layout)), std::exception);
    EXPECT_EQ(Read(target), bundle);
}

// F03 (PR #161): a transaction never writes, deletes or restores an asset through a symbolic link. Renaming a
// staged file over a link replaces the link with a regular file and leaves the file it leads to unchanged.

namespace
{
/** @brief Creates a symbolic link to a file; `false` when the platform refuses it (the caller skips). */
bool CreateFileLink(const std::filesystem::path& target, const std::filesystem::path& link)
{
    std::error_code error;
    std::filesystem::create_symlink(target, link, error);
    return !error;
}

/** @brief Creates a symbolic link to a folder; `false` when the platform refuses it (the caller skips). */
bool CreateFolderLink(const std::filesystem::path& target, const std::filesystem::path& link)
{
    std::error_code error;
    std::filesystem::create_directory_symlink(target, link, error);
    return !error;
}

/** @brief Tells whether @p path is still a symbolic link that leads to @p target. */
bool IsLinkTo(const std::filesystem::path& path, const std::filesystem::path& target)
{
    std::error_code error;
    return std::filesystem::is_symlink(std::filesystem::symlink_status(path, error)) &&
           std::filesystem::read_symlink(path, error) == target && !error;
}

/** @brief Number of entries of one folder: a staging or backup file left behind shows up here. */
std::ptrdiff_t EntryCount(const std::filesystem::path& folder)
{
    return std::distance(std::filesystem::directory_iterator(folder), std::filesystem::directory_iterator());
}

/**
 * @brief Runs one transaction that is expected to fail.
 * @return The message of the failure, or an empty string when the transaction succeeded.
 */
std::string CommitFailure(const std::vector<AssetFileWrite>& writes,
                          const std::vector<std::filesystem::path>& deletions,
                          const editor::internal::FileCommitCheckpoint& checkpoint = {})
{
    try
    {
        CommitAssetFiles(writes, deletions, checkpoint);
    }
    catch (const std::exception& exception)
    {
        return exception.what();
    }
    return {};
}

/** @brief Fault injection: the promotion of every file named `window.json` fails. */
void FailPromotionOfTheWindow(const FileCommitPoint point, const std::filesystem::path& path)
{
    if (point == FileCommitPoint::Promote && path.filename() == "window.json")
    {
        throw std::runtime_error("injected promotion failure");
    }
}
} // namespace

TEST_F(EditorFileCommitTests, WriteThroughAFileLinkIsRefusedAndKeepsTheLinkAndItsTarget)
{
    const auto target = root / "shared" / "page.json";
    std::filesystem::create_directory(target.parent_path());
    Write(target, "original");
    const auto link = root / "page.json";
    if (!CreateFileLink(target, link))
    {
        GTEST_SKIP() << "symbolic links cannot be created here";
    }

    const std::string failure = CommitFailure({{link, "new"}}, {});

    EXPECT_NE(failure.find("'" + link.string() + "' is a symbolic link to '" + target.string() + "'"), std::string::npos)
        << failure;
    EXPECT_TRUE(IsLinkTo(link, target)) << "the link was replaced by a regular file";
    EXPECT_EQ(Read(target), "original");
    EXPECT_EQ(EntryCount(root), 2) << "nothing is staged before the targets are validated";
}

TEST_F(EditorFileCommitTests, DeletionOfAFileLinkIsRefused)
{
    const auto target = root / "shared" / "track_box.json";
    std::filesystem::create_directory(target.parent_path());
    Write(target, "template");
    const auto link = root / "track_box.json";
    if (!CreateFileLink(target, link))
    {
        GTEST_SKIP() << "symbolic links cannot be created here";
    }

    const std::string failure = CommitFailure({{root / "threat_box.json", "moved template", false}}, {link});

    EXPECT_NE(failure.find("'" + link.string() + "' is a symbolic link to '" + target.string() + "'"), std::string::npos)
        << failure;
    EXPECT_TRUE(IsLinkTo(link, target));
    EXPECT_EQ(Read(target), "template");
    EXPECT_FALSE(std::filesystem::exists(root / "threat_box.json"));
}

TEST_F(EditorFileCommitTests, DanglingLinkIsNeitherReplacedNorUsedAsANewFile)
{
    const auto link = root / "threat_box.json";
    if (!CreateFileLink("gone.json", link))
    {
        GTEST_SKIP() << "symbolic links cannot be created here";
    }

    for (const bool replaceExisting : {true, false})
    {
        const std::string failure = CommitFailure({{link, "new template", replaceExisting}}, {});

        EXPECT_NE(failure.find("'" + link.string() + "' is a symbolic link to the missing file '" +
                               (root / "gone.json").string() + "'"),
                  std::string::npos)
            << "replaceExisting " << replaceExisting << ": " << failure;
        EXPECT_TRUE(IsLinkTo(link, "gone.json"));
        EXPECT_FALSE(std::filesystem::exists(root / "gone.json"));
        EXPECT_EQ(EntryCount(root), 1);
    }
}

TEST_F(EditorFileCommitTests, RollbackNeverLeavesARegularFileInPlaceOfALink)
{
    // The link is promoted first; the window then fails and the rollback restores the backup over the link.
    const auto target = root / "shared" / "page.json";
    std::filesystem::create_directory(target.parent_path());
    Write(target, "original page");
    const auto link = root / "page.json";
    const auto window = root / "window.json";
    Write(window, "original window");
    if (!CreateFileLink(target, link))
    {
        GTEST_SKIP() << "symbolic links cannot be created here";
    }

    const std::string failure =
        CommitFailure({{link, "new page"}, {window, "new window"}}, {}, FailPromotionOfTheWindow);

    EXPECT_NE(failure.find("is a symbolic link"), std::string::npos) << failure;
    EXPECT_TRUE(IsLinkTo(link, target)) << "the link topology was not restored: " << failure;
    EXPECT_EQ(Read(target), "original page");
    EXPECT_EQ(Read(window), "original window");
    EXPECT_EQ(EntryCount(root), 3);
}

TEST_F(EditorFileCommitTests, OneFileWrittenThroughItsLinkAndItsOwnPathIsRefusedAsALink)
{
    const auto target = root / "page.json";
    Write(target, "original");
    const auto link = root / "alias.json";
    if (!CreateFileLink("page.json", link))
    {
        GTEST_SKIP() << "symbolic links cannot be created here";
    }

    const std::string failure = CommitFailure({{target, "first"}, {link, "second"}}, {});

    // The collision is real too, but only the link tells the user what to change.
    EXPECT_NE(failure.find("'" + link.string() + "' is a symbolic link to '" + target.string() + "'"), std::string::npos)
        << failure;
    EXPECT_TRUE(IsLinkTo(link, "page.json"));
    EXPECT_EQ(Read(target), "original");
}

TEST_F(EditorFileCommitTests, FileBelowALinkedFolderOfTheAssetRootIsRefusedButARootBehindALinkIsNot)
{
    const auto outside = root / "outside";
    std::filesystem::create_directory(outside);
    Write(outside / "page.json", "shared page");
    const auto assets = root / "assets";
    std::filesystem::create_directory(assets);
    const auto linkedFolder = assets / "linked";
    const auto assetsLink = root / "assets_link";
    if (!CreateFolderLink(outside, linkedFolder) || !CreateFolderLink(assets, assetsLink))
    {
        GTEST_SKIP() << "symbolic links to folders cannot be created here";
    }

    editor::internal::AssetCommitOutcome outcome;
    std::string failure;
    try
    {
        outcome = editor::internal::CommitAssetFilesReportingCleanup(
            {{linkedFolder / "page.json", "new page"}}, {}, {}, nullptr, assets);
    }
    catch (const std::exception& exception)
    {
        failure = exception.what();
    }

    EXPECT_NE(failure.find("The folder '" + linkedFolder.string() + "' on the path of '" +
                           (linkedFolder / "page.json").string() + "' is a symbolic link to '" + outside.string() + "'"),
              std::string::npos)
        << failure;
    EXPECT_TRUE(IsLinkTo(linkedFolder, outside));
    EXPECT_EQ(Read(outside / "page.json"), "shared page");
    EXPECT_EQ(EntryCount(outside), 1);

    // Only the folders below the root are checked: a project opened through a link to its folder still saves.
    EXPECT_NO_THROW(outcome = editor::internal::CommitAssetFilesReportingCleanup(
                        {{assetsLink / "window.json", "window"}}, {}, {}, nullptr, assetsLink));
    EXPECT_TRUE(outcome.cleanupFailures.empty()) << outcome.cleanupFailures;
    EXPECT_EQ(Read(assets / "window.json"), "window");
}

// R4C-04 (PR #161): a write that would not change the bytes of a file is not a write. Save rewrites every file of
// the window, so one unchanged file behind a link must neither block it nor be replaced.

namespace
{
/** @brief Fault injection: staging any file named `page.json` fails, so a test sees whether it was staged. */
void FailStagingOfThePage(const FileCommitPoint point, const std::filesystem::path& path)
{
    if (point == FileCommitPoint::Stage && path.filename() == "page.json")
    {
        throw std::runtime_error("the unchanged page was staged");
    }
}
} // namespace

TEST_F(EditorFileCommitTests, UnchangedFileIsNeitherStagedNorRewrittenAndKeepsAnExactRevision)
{
    const auto page = root / "page.json";
    Write(page, "same bytes");
    const auto pastTime = std::filesystem::last_write_time(page) - std::chrono::hours(1);
    std::filesystem::last_write_time(page, pastTime);
    const auto window = root / "window.json";
    Write(window, "old window");
    mfd::AssetFileRevisions revisions;

    EXPECT_NO_THROW(CommitAssetFiles({{page, "same bytes"}, {window, "new window"}}, {}, FailStagingOfThePage, &revisions));

    EXPECT_EQ(std::filesystem::last_write_time(page), pastTime) << "an unchanged file is not rewritten";
    EXPECT_EQ(Read(window), "new window");
    ASSERT_EQ(revisions.count(page), 1U) << "the watcher needs the revision of every file of the transaction";
    EXPECT_EQ(revisions.at(page).writeTime, pastTime);
    EXPECT_EQ(revisions.at(page).fingerprint, mfd::MakeAssetFileRevision("same bytes", {}).fingerprint);
    EXPECT_EQ(EntryCount(root), 2);
}

TEST_F(EditorFileCommitTests, UnchangedFileBehindALinkIsSkippedAndAChangedOneIsRefused)
{
    const auto target = root / "shared" / "track_box.json";
    std::filesystem::create_directory(target.parent_path());
    Write(target, "template");
    const auto link = root / "track_box.json";
    const auto window = root / "window.json";
    Write(window, "old window");
    if (!CreateFileLink(target, link))
    {
        GTEST_SKIP() << "symbolic links cannot be created here";
    }
    mfd::AssetFileRevisions revisions;

    EXPECT_NO_THROW(CommitAssetFiles({{link, "template"}, {window, "new window"}}, {}, {}, &revisions));
    EXPECT_TRUE(IsLinkTo(link, target));
    EXPECT_EQ(Read(window), "new window");
    ASSERT_EQ(revisions.count(link), 1U);
    EXPECT_EQ(revisions.at(link).writeTime, std::filesystem::last_write_time(link));

    // Same size, last byte different: the comparison reads to the end before it decides.
    const std::string failure = CommitFailure({{link, "templatE"}, {window, "newer window"}}, {});

    EXPECT_NE(failure.find("'" + link.string() + "' is a symbolic link to '" + target.string() + "'"), std::string::npos)
        << failure;
    EXPECT_TRUE(IsLinkTo(link, target));
    EXPECT_EQ(Read(target), "template");
    EXPECT_EQ(Read(window), "new window");
}

TEST_F(EditorFileCommitTests, NewFileTargetThatIsALiveLinkIsRefusedAsALink)
{
    // R4C-05: the existence test of a new file came first and hid the link behind "already exists".
    const auto target = root / "shared" / "threat_box.json";
    std::filesystem::create_directory(target.parent_path());
    Write(target, "other template");
    const auto link = root / "threat_box.json";
    if (!CreateFileLink(target, link))
    {
        GTEST_SKIP() << "symbolic links cannot be created here";
    }

    const std::string failure = CommitFailure({{link, "moved template", false}}, {});

    EXPECT_NE(failure.find("'" + link.string() + "' is a symbolic link to '" + target.string() + "'"), std::string::npos)
        << failure;
    EXPECT_TRUE(IsLinkTo(link, target));
    EXPECT_EQ(Read(target), "other template");
}

// R4F-01, R4F-06 (PR #161): the commit examines and writes the file the operating system resolves, never a file
// that a lexical `..` folding names instead, and the byte comparison reads past its first block.

TEST_F(EditorFileCommitTests, AParentReferenceAfterAFolderLinkIsCheckedAndWrittenWhereItLands)
{
    // `assets/pages` leads to `assets/variant/pages`, so `assets/pages/../lamp.json` is `assets/variant/lamp.json`.
    const auto assets = root / "assets";
    const auto variant = assets / "variant";
    std::filesystem::create_directories(variant / "pages");
    Write(variant / "lamp.json", "loaded lamp");
    Write(assets / "lamp.json", "another lamp");
    const auto pagesLink = assets / "pages";
    if (!CreateFolderLink(variant / "pages", pagesLink))
    {
        GTEST_SKIP() << "symbolic links to folders cannot be created here";
    }
    const auto named = assets / "pages" / ".." / "lamp.json";
    std::error_code equivalentError;
    if (!std::filesystem::equivalent(named, variant / "lamp.json", equivalentError) || equivalentError)
    {
        GTEST_SKIP() << "this system folds `..` before it follows links (Windows): the folded file is the file every "
                        "program opens";
    }

    editor::internal::AssetCommitOutcome outcome;
    std::string failure;
    try
    {
        outcome = editor::internal::CommitAssetFilesReportingCleanup({{named, "edited lamp"}}, {}, {}, nullptr, assets);
    }
    catch (const std::exception& exception)
    {
        failure = exception.what();
    }

    EXPECT_NE(failure.find("The folder '" + pagesLink.string() + "' on the path of '" + named.string() +
                           "' is a symbolic link"),
              std::string::npos)
        << failure;
    EXPECT_EQ(Read(variant / "lamp.json"), "loaded lamp");
    EXPECT_EQ(Read(assets / "lamp.json"), "another lamp");
    EXPECT_TRUE(IsLinkTo(pagesLink, variant / "pages"));

    // Without a root the folder is not checked: the bytes land in the file the path resolves to, and the
    // revision names that file.
    mfd::AssetFileRevisions revisions;
    EXPECT_NO_THROW(CommitAssetFiles({{named, "edited lamp"}}, {}, {}, &revisions));
    EXPECT_EQ(Read(variant / "lamp.json"), "edited lamp");
    EXPECT_EQ(Read(assets / "lamp.json"), "another lamp");
    ASSERT_EQ(revisions.size(), 1U);
    EXPECT_EQ(revisions.begin()->first, variant / "lamp.json");
}

TEST_F(EditorFileCommitTests, ADifferenceAfterTheFirstComparedBlockIsWritten)
{
    const auto page = root / "page.json";
    const std::string original(40U * 1024U, 'a');
    std::string edited = original;
    edited[20U * 1024U] = 'b';
    Write(page, original);

    EXPECT_NO_THROW(CommitAssetFiles({{page, edited}}, {}));
    EXPECT_EQ(Read(page), edited);

    // The same bytes again: nothing is staged.
    EXPECT_NO_THROW(CommitAssetFiles({{page, edited}}, {}, FailStagingOfThePage));
}

TEST_F(EditorFileCommitTests, EverySpellingOfTheRootAndOfTheFileKeepsTheFolderCheck)
{
    // R4V3-N5: `realRoot/assets/pages` is a folder link; the root reaches `assets` through `rootLink`.
    const auto realRoot = root / "real";
    const auto assets = realRoot / "assets";
    std::filesystem::create_directories(assets / "variant");
    const auto rootLink = root / "rootLink";
    if (!CreateFolderLink(realRoot, rootLink) || !CreateFolderLink(assets / "variant", assets / "pages"))
    {
        GTEST_SKIP() << "symbolic links to folders cannot be created here";
    }
    const std::vector<std::pair<std::filesystem::path, std::filesystem::path>> spellings {
        {assets, assets / "pages" / "p.json"},
        {root / "." / "real" / "assets", root / "." / "real" / "assets" / "pages" / "p.json"},
        {assets, assets / "." / "pages" / "p.json"},
        {rootLink / "assets", assets / "pages" / "p.json"},
        {assets, rootLink / "assets" / "pages" / "p.json"}};

    for (const auto& spelling : spellings)
    {
        const std::string refusal = editor::internal::DescribeLinkOnAssetPath(spelling.second, spelling.first);

        EXPECT_NE(refusal.find("is a symbolic link"), std::string::npos)
            << "root " << spelling.first << ", file " << spelling.second << ": " << refusal;
    }
    EXPECT_FALSE(std::filesystem::exists(assets / "variant" / "p.json"));
}

// R4V4-07 (PR #161): the resolved-root fallback never tests the bare root path nor a root name alone. On Windows
// the first element of `C:\a\b.json` is `C:`, which resolves to the current folder of drive C: and could make
// every folder above the asset root count as below it.

TEST(EditorAssetRootCandidatesTests, OnlyAbsoluteLeadingFoldersBelowTheRootPathAreCandidates)
{
    const std::filesystem::path file = std::filesystem::path("/") / "a" / "b" / "c.json";

    const std::vector<std::filesystem::path> candidates = editor::internal::AssetRootCandidates(file);

    const std::vector<std::filesystem::path> expected {file.root_path() / "a", file.root_path() / "a" / "b"};
    EXPECT_EQ(candidates, expected);
    for (const std::filesystem::path& candidate : candidates)
    {
        EXPECT_TRUE(candidate.has_root_directory()) << candidate;
        EXPECT_NE(candidate, file.root_path()) << "the bare root path is never a candidate";
        EXPECT_NE(candidate, file.root_name()) << "a root name alone is never a candidate";
    }
}

TEST(EditorAssetRootCandidatesTests, APathWithoutRootDirectoryHasNoCandidate)
{
    // Relative, and drive-relative where the grammar has a root name: nothing can be resolved safely.
    EXPECT_TRUE(editor::internal::AssetRootCandidates(std::filesystem::path("a") / "b" / "c.json").empty());
    EXPECT_TRUE(editor::internal::AssetRootCandidates(std::filesystem::path("C:") / "a" / "c.json").empty());
    EXPECT_TRUE(editor::internal::AssetRootCandidates(std::filesystem::path("/") / "c.json").empty());
}

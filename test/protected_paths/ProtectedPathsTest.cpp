#include <gtest/gtest.h>

#include "network/ProtectedPaths.h"

using protectedpaths::isPluginPath;
using protectedpaths::isSensitivePath;
using protectedpaths::PathAccess;

TEST(ProtectedPaths, CredentialStoresAreSensitive) {
  EXPECT_TRUE(isSensitivePath("/.crosspoint/wifi.json"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/opds.json"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/koreader.json"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/wifi.json.tmp"));
  EXPECT_TRUE(isSensitivePath("/.CrossPoint/WIFI.json"));
}

TEST(ProtectedPaths, UsbPublicationFilesArePrivate) {
  for (const auto access : {PathAccess::Read, PathAccess::Write, PathAccess::Remove}) {
    for (const auto path : {"/.crosspoint/usb-upload.tmp", "/.crosspoint/usb-upload-v2.tmp", "/.crosspoint/USBRPL.ACT",
                            "/.crosspoint/usbrpl.jrn", "/.crosspoint/USBRPL.DEL", "/.crosspoint/usbrpl.old"}) {
      EXPECT_TRUE(isSensitivePath(path, access)) << path;
    }
  }
  EXPECT_TRUE(isSensitivePath("/.crosspoint", PathAccess::Remove));
  EXPECT_FALSE(isSensitivePath("/Books/usbrpl.epub", PathAccess::Write));
}

TEST(ProtectedPaths, SpellingVariantsCannotDodgeTheMatch) {
  EXPECT_TRUE(isSensitivePath("/.crosspoint/./wifi.json"));
  EXPECT_TRUE(isSensitivePath("//.crosspoint//wifi.json"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/plugins/../wifi.json"));
  EXPECT_TRUE(isSensitivePath(".crosspoint/opds.json"));
}

TEST(ProtectedPaths, NamesSdFatWouldTrimOrAliasStillMatch) {
  EXPECT_TRUE(isSensitivePath("/.crosspoint/wifi.json."));
  EXPECT_TRUE(isSensitivePath("/.crosspoint./wifi.json"));
  EXPECT_TRUE(isSensitivePath("/ .crosspoint/ wifi.json"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint ./opds.json"));
  EXPECT_TRUE(isSensitivePath("/CROSSP~1/wifi.json"));
  EXPECT_TRUE(isSensitivePath("/CRO~AB12/wifi.json"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/WIFI~1.JSO"));
  EXPECT_FALSE(isSensitivePath("/Books/Photos/IMG~1.JPG"));  // too deep to reach a store
  EXPECT_FALSE(isSensitivePath("/Books/a~b.epub"));
}

TEST(ProtectedPaths, EverythingElseStaysReachable) {
  EXPECT_FALSE(isSensitivePath("/.crosspoint/settings.json"));
  EXPECT_FALSE(isSensitivePath("/.crosspoint/library.idx"));
  EXPECT_FALSE(isSensitivePath("/.crosspoint/month-wallpaper.json"));
  EXPECT_FALSE(isSensitivePath("/.fonts/Noto/Noto_14.cpfont"));
  EXPECT_FALSE(isSensitivePath("/Books/wifi.json"));
}

TEST(ProtectedPaths, PluginPathRules) {
  EXPECT_FALSE(isPluginPath("/.crosspoint/plugins/../wifi.json"));
  EXPECT_FALSE(isPluginPath("/.crosspoint/./koreader.json"));
  EXPECT_FALSE(isPluginPath("relative/path"));
  EXPECT_FALSE(isPluginPath("/"));
  EXPECT_TRUE(isPluginPath("/.crosspoint/month-wallpaper.json"));
  EXPECT_TRUE(isPluginPath("/Books/new.epub"));
}

TEST(ProtectedPaths, DeletionQueueAllowsHostReadsAndBlocksGeneralWrites) {
  const char* queue = "/zDev/Library deletions";
  const char* payload = "/ZDEV/ Library Deletions. /event/Books/title.epub.held";
  EXPECT_FALSE(isSensitivePath(queue));
  EXPECT_FALSE(isSensitivePath(payload));
  EXPECT_TRUE(isSensitivePath(queue, PathAccess::Write));
  EXPECT_TRUE(isSensitivePath(payload, PathAccess::Write));
  EXPECT_TRUE(isSensitivePath("/zDev/foo/.././Library deletions/event/.committed", PathAccess::Remove));
  EXPECT_TRUE(isSensitivePath("/zDev/LIBRAR~1/event/Books/title.epub.held", PathAccess::Write));
  EXPECT_FALSE(isPluginPath(payload));
}

TEST(ProtectedPaths, DevelopmentFolderKeepsOrdinaryFilesButCannotBeRemovedWithTheQueue) {
  EXPECT_FALSE(isSensitivePath("/zDev", PathAccess::Write));
  EXPECT_TRUE(isSensitivePath("/ZDEV. ", PathAccess::Remove));
  EXPECT_TRUE(protectedpaths::isBookDeletionPath("/zDev", PathAccess::Remove));
  EXPECT_FALSE(isSensitivePath("/zDev/DEL63.BIN", PathAccess::Write));
  EXPECT_FALSE(isSensitivePath("/zDev/Library deletions backup/book.epub", PathAccess::Write));
  EXPECT_FALSE(isSensitivePath("/Books/Library deletions/book.epub", PathAccess::Remove));
}

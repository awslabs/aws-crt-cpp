/**
 * Copyright Amazon.com, Inc. or its affiliates. All Rights Reserved.
 * SPDX-License-Identifier: Apache-2.0.
 */

#include <aws/crt/Api.h>
#include <aws/crt/Profile.h>
#include <aws/testing/aws_test_harness.h>

#include <cstdio>
#include <fstream>
#include <string>

using namespace Aws::Crt;

namespace
{
    class TestProfileFiles
    {
      public:
        TestProfileFiles(const char *configContents, const char *credentialsContents)
            : m_configPath("aws_crt_cpp_profile_config_test"),
              m_credentialsPath("aws_crt_cpp_profile_credentials_test"),
              m_valid(Write(m_configPath, configContents) && Write(m_credentialsPath, credentialsContents))
        {
        }

        ~TestProfileFiles()
        {
            std::remove(m_configPath.c_str());
            std::remove(m_credentialsPath.c_str());
        }

        bool IsValid() const { return m_valid; }
        const std::string &ConfigPath() const { return m_configPath; }
        const std::string &CredentialsPath() const { return m_credentialsPath; }

      private:
        static bool Write(const std::string &path, const char *contents)
        {
            std::ofstream file(path, std::ios::binary);
            file << contents;
            return file.good();
        }

        std::string m_configPath;
        std::string m_credentialsPath;
        bool m_valid;
    };
} // namespace

static int s_ProfileCollectionReadsProperties(struct aws_allocator *allocator, void *)
{
    ApiHandle apiHandle(allocator);
    const char *contents = "[default]\n"
                           "aws_access_key_id = access-key\n"
                           "aws_secret_access_key = secret-key\n"
                           "credential_process = example-command\n";

    auto profiles =
        ProfileCollection::CreateFromBuffer(ByteCursorFromCString(contents), ProfileSourceType::Credentials, allocator);
    ASSERT_TRUE(profiles);

    auto profile = profiles->GetProfile(ByteCursorFromCString("default"));
    ASSERT_TRUE(profile);
    ASSERT_TRUE(profile->HasProperty(ByteCursorFromCString("aws_access_key_id")));

    auto process = profile->GetProperty(ByteCursorFromCString("credential_process"));
    ASSERT_TRUE(process);
    ASSERT_TRUE(*process == "example-command");

    return AWS_OP_SUCCESS;
}

AWS_TEST_CASE(ProfileCollectionReadsProperties, s_ProfileCollectionReadsProperties)

static int s_ProfileCollectionMergesFiles(struct aws_allocator *allocator, void *)
{
    ApiHandle apiHandle(allocator);
    TestProfileFiles files(
        "[default]\n"
        "region = us-west-2\n"
        "aws_access_key_id = config-key\n",
        "[default]\n"
        "aws_access_key_id = credentials-key\n"
        "aws_secret_access_key = secret-key\n");
    ASSERT_TRUE(files.IsValid());

    ProfileCollectionConfig config;
    config.ConfigFileNameOverride = ByteCursorFromCString(files.ConfigPath().c_str());
    config.CredentialsFileNameOverride = ByteCursorFromCString(files.CredentialsPath().c_str());
    auto profiles = ProfileCollection::CreateFromFiles(config, allocator);
    ASSERT_TRUE(profiles);

    auto profile = profiles->GetProfile(ByteCursorFromCString("default"));
    ASSERT_TRUE(profile);
    ASSERT_TRUE(profile->HasProperty(ByteCursorFromCString("region")));

    auto accessKey = profile->GetProperty(ByteCursorFromCString("aws_access_key_id"));
    ASSERT_TRUE(accessKey);
    ASSERT_TRUE(*accessKey == "credentials-key");

    return AWS_OP_SUCCESS;
}

AWS_TEST_CASE(ProfileCollectionMergesFiles, s_ProfileCollectionMergesFiles)

/**
 * Copyright Amazon.com, Inc. or its affiliates. All Rights Reserved.
 * SPDX-License-Identifier: Apache-2.0.
 */

#include <aws/common/environment.h>
#include <aws/common/string.h>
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
        TestProfileFiles(const char *name, const char *configContents, const char *credentialsContents)
            : m_configPath(std::string(name) + "_config"), m_credentialsPath(std::string(name) + "_credentials"),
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

    class EnvironmentGuard
    {
      public:
        EnvironmentGuard(Allocator *allocator, const char *name)
            : m_name(aws_string_new_from_c_str(allocator, name)), m_original(nullptr)
        {
            aws_get_environment_value(allocator, m_name, &m_original);
        }

        ~EnvironmentGuard()
        {
            if (m_original)
            {
                aws_set_environment_value(m_name, m_original);
            }
            else
            {
                aws_unset_environment_value(m_name);
            }
            aws_string_destroy(m_original);
            aws_string_destroy(m_name);
        }

        int Set(Allocator *allocator, const char *value)
        {
            aws_string *environmentValue = aws_string_new_from_c_str(allocator, value);
            int result = aws_set_environment_value(m_name, environmentValue);
            aws_string_destroy(environmentValue);
            return result;
        }

        int Unset() { return aws_unset_environment_value(m_name); }

      private:
        aws_string *m_name;
        aws_string *m_original;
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

static int s_ProfileCollectionInvalidGetProfile(struct aws_allocator *allocator, void *)
{
    ApiHandle apiHandle(allocator);
    ProfileCollection profiles(nullptr, allocator);

    ASSERT_TRUE(!profiles);
    ASSERT_TRUE(!profiles.GetProfile(ByteCursorFromCString("default")));

    return AWS_OP_SUCCESS;
}

AWS_TEST_CASE(ProfileCollectionInvalidGetProfile, s_ProfileCollectionInvalidGetProfile)

static int s_ProfileCollectionResolvesProfileName(struct aws_allocator *allocator, void *)
{
    ApiHandle apiHandle(allocator);
    EnvironmentGuard profileEnvironment(allocator, "AWS_PROFILE");

    ASSERT_SUCCESS(profileEnvironment.Set(allocator, "environment-profile"));
    ASSERT_TRUE(ProfileCollection::ResolveProfileName({}, allocator) == "environment-profile");
    ASSERT_TRUE(
        ProfileCollection::ResolveProfileName(ByteCursorFromCString("explicit-profile"), allocator) ==
        "explicit-profile");

    ASSERT_SUCCESS(profileEnvironment.Unset());
    ASSERT_TRUE(ProfileCollection::ResolveProfileName({}, allocator) == "default");

    return AWS_OP_SUCCESS;
}

AWS_TEST_CASE(ProfileCollectionResolvesProfileName, s_ProfileCollectionResolvesProfileName)

static int s_ProfileCollectionReadsSingleFile(struct aws_allocator *allocator, void *)
{
    ApiHandle apiHandle(allocator);
    TestProfileFiles files(
        "aws_crt_cpp_profile_single_file",
        "[default]\n"
        "region = us-west-2\n"
        "aws_access_key_id = config-key\n",
        "[default]\n"
        "aws_access_key_id = credentials-key\n"
        "aws_secret_access_key = secret-key\n");
    ASSERT_TRUE(files.IsValid());

    auto profiles = ProfileCollection::CreateFromFile(
        ByteCursorFromCString(files.ConfigPath().c_str()), ProfileSourceType::Config, allocator);
    ASSERT_TRUE(profiles);

    auto profile = profiles->GetProfile(ByteCursorFromCString("default"));
    ASSERT_TRUE(profile);
    auto accessKey = profile->GetProperty(ByteCursorFromCString("aws_access_key_id"));
    ASSERT_TRUE(accessKey);
    ASSERT_TRUE(*accessKey == "config-key");
    ASSERT_TRUE(!profile->HasProperty(ByteCursorFromCString("aws_secret_access_key")));

    return AWS_OP_SUCCESS;
}

AWS_TEST_CASE(ProfileCollectionReadsSingleFile, s_ProfileCollectionReadsSingleFile)

static int s_ProfileCollectionReadsNamedSections(struct aws_allocator *allocator, void *)
{
    ApiHandle apiHandle(allocator);
    const char *contents = "[profile development]\n"
                           "region = us-west-2\n"
                           "sso_session = company\n"
                           "services = local\n"
                           "\n"
                           "[sso-session company]\n"
                           "sso_region = us-east-1\n"
                           "\n"
                           "[services local]\n"
                           "s3 =\n"
                           "  endpoint_url = http://localhost:9000\n";

    auto profiles =
        ProfileCollection::CreateFromBuffer(ByteCursorFromCString(contents), ProfileSourceType::Config, allocator);
    ASSERT_TRUE(profiles);

    auto profile = profiles->GetSection(ProfileSectionType::Profile, ByteCursorFromCString("development"));
    ASSERT_TRUE(profile);
    auto region = profile->GetProperty(ByteCursorFromCString("region"));
    ASSERT_TRUE(region);
    ASSERT_TRUE(*region == "us-west-2");

    auto ssoSession = profiles->GetSection(ProfileSectionType::SsoSession, ByteCursorFromCString("company"));
    ASSERT_TRUE(ssoSession);
    auto ssoRegion = ssoSession->GetProperty(ByteCursorFromCString("sso_region"));
    ASSERT_TRUE(ssoRegion);
    ASSERT_TRUE(*ssoRegion == "us-east-1");

    auto services = profiles->GetSection(ProfileSectionType::Services, ByteCursorFromCString("local"));
    ASSERT_TRUE(services);
    ASSERT_TRUE(!services->GetSubProperty(ByteCursorFromCString("missing"), ByteCursorFromCString("endpoint_url")));
    ASSERT_TRUE(!services->GetSubProperty(ByteCursorFromCString("s3"), ByteCursorFromCString("missing")));

    profiles.reset();
    auto endpoint = services->GetSubProperty(ByteCursorFromCString("s3"), ByteCursorFromCString("endpoint_url"));
    ASSERT_TRUE(endpoint);
    ASSERT_TRUE(*endpoint == "http://localhost:9000");

    return AWS_OP_SUCCESS;
}

AWS_TEST_CASE(ProfileCollectionReadsNamedSections, s_ProfileCollectionReadsNamedSections)

static int s_ProfileCollectionMergesFiles(struct aws_allocator *allocator, void *)
{
    ApiHandle apiHandle(allocator);
    TestProfileFiles files(
        "aws_crt_cpp_profile_merge",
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

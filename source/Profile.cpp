/**
 * Copyright Amazon.com, Inc. or its affiliates. All Rights Reserved.
 * SPDX-License-Identifier: Apache-2.0.
 */

#include <aws/crt/Profile.h>

#include <aws/common/byte_buf.h>
#include <aws/common/string.h>
#include <aws/sdkutils/aws_profile.h>

namespace Aws
{
    namespace Crt
    {
        namespace
        {
            enum aws_profile_source_type ToProfileSourceType(ProfileSourceType source) noexcept
            {
                return source == ProfileSourceType::Config ? AWS_PST_CONFIG : AWS_PST_CREDENTIALS;
            }

            const aws_profile_property *FindProperty(
                const aws_profile *profile,
                ByteCursor name,
                Allocator *allocator) noexcept
            {
                aws_string *propertyName = aws_string_new_from_cursor(allocator, &name);
                if (!propertyName)
                {
                    return nullptr;
                }

                const aws_profile_property *property = aws_profile_get_property(profile, propertyName);
                aws_string_destroy(propertyName);
                return property;
            }

            String CopyString(const aws_string *value, Allocator *allocator)
            {
                String result{StlAllocator<char>(allocator)};
                if (value)
                {
                    result.assign(reinterpret_cast<const char *>(aws_string_bytes(value)), value->len);
                }
                return result;
            }
        } // namespace

        ProfileCollectionConfig::ProfileCollectionConfig() noexcept
            : ConfigFileNameOverride{0, nullptr}, CredentialsFileNameOverride{0, nullptr}
        {
        }

        Profile::Profile(
            const std::shared_ptr<aws_profile_collection> &collection,
            const aws_profile *profile,
            Allocator *allocator) noexcept
            : m_collection(collection), m_profile(profile), m_allocator(allocator)
        {
        }

        bool Profile::HasProperty(ByteCursor name) const noexcept
        {
            return m_profile && FindProperty(m_profile, name, m_allocator);
        }

        Optional<String> Profile::GetProperty(ByteCursor name) const noexcept
        {
            if (!m_profile)
            {
                return {};
            }

            const aws_profile_property *property = FindProperty(m_profile, name, m_allocator);
            if (!property)
            {
                return {};
            }

            return CopyString(aws_profile_property_get_value(property), m_allocator);
        }

        ProfileCollection::ProfileCollection(aws_profile_collection *collection, Allocator *allocator) noexcept
            : m_collection(collection, aws_profile_collection_release), m_allocator(allocator)
        {
        }

        std::shared_ptr<ProfileCollection> ProfileCollection::CreateFromFiles(
            const ProfileCollectionConfig &config,
            Allocator *allocator) noexcept
        {
            const ByteCursor *configOverride =
                config.ConfigFileNameOverride.ptr ? &config.ConfigFileNameOverride : nullptr;
            const ByteCursor *credentialsOverride =
                config.CredentialsFileNameOverride.ptr ? &config.CredentialsFileNameOverride : nullptr;

            aws_string *configPath = aws_get_config_file_path(allocator, configOverride);
            aws_string *credentialsPath = aws_get_credentials_file_path(allocator, credentialsOverride);
            aws_profile_collection *configProfiles =
                configPath ? aws_profile_collection_new_from_file(allocator, configPath, AWS_PST_CONFIG) : nullptr;
            aws_profile_collection *credentialsProfiles =
                credentialsPath ? aws_profile_collection_new_from_file(allocator, credentialsPath, AWS_PST_CREDENTIALS)
                                : nullptr;
            aws_profile_collection *merged =
                aws_profile_collection_new_from_merge(allocator, configProfiles, credentialsProfiles);

            aws_profile_collection_release(configProfiles);
            aws_profile_collection_release(credentialsProfiles);
            aws_string_destroy(configPath);
            aws_string_destroy(credentialsPath);

            return merged ? MakeShared<ProfileCollection>(allocator, merged, allocator) : nullptr;
        }

        std::shared_ptr<ProfileCollection> ProfileCollection::CreateFromBuffer(
            ByteCursor contents,
            ProfileSourceType source,
            Allocator *allocator) noexcept
        {
            aws_byte_buf buffer = aws_byte_buf_from_array(contents.ptr, contents.len);
            aws_profile_collection *collection =
                aws_profile_collection_new_from_buffer(allocator, &buffer, ToProfileSourceType(source));
            return collection ? MakeShared<ProfileCollection>(allocator, collection, allocator) : nullptr;
        }

        Optional<Profile> ProfileCollection::GetProfile(ByteCursor name) const noexcept
        {
            if (!m_collection)
            {
                return {};
            }

            aws_string *profileName = aws_string_new_from_cursor(m_allocator, &name);
            if (!profileName)
            {
                return {};
            }

            const aws_profile *profile = aws_profile_collection_get_profile(m_collection.get(), profileName);
            aws_string_destroy(profileName);
            if (!profile)
            {
                return {};
            }

            return Profile(m_collection, profile, m_allocator);
        }

        String ProfileCollection::ResolveProfileName(ByteCursor overrideName, Allocator *allocator) noexcept
        {
            const ByteCursor *overrideCursor = overrideName.ptr ? &overrideName : nullptr;
            aws_string *profileName = aws_get_profile_name(allocator, overrideCursor);
            String result = CopyString(profileName, allocator);
            aws_string_destroy(profileName);
            return result;
        }
    } // namespace Crt
} // namespace Aws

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

            enum aws_profile_section_type ToProfileSectionType(ProfileSectionType type) noexcept
            {
                switch (type)
                {
                    case ProfileSectionType::SsoSession:
                        return AWS_PROFILE_SECTION_TYPE_SSO_SESSION;
                    case ProfileSectionType::Services:
                        return AWS_PROFILE_SECTION_TYPE_SERVICES;
                    case ProfileSectionType::Profile:
                    default:
                        return AWS_PROFILE_SECTION_TYPE_PROFILE;
                }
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

        Profile::Profile(aws_profile_collection *collection, const aws_profile *profile) noexcept
            : m_collection(aws_profile_collection_acquire(collection)), m_profile(profile)
        {
        }

        Profile::Profile(const Profile &other) noexcept
            : m_collection(aws_profile_collection_acquire(other.m_collection)), m_profile(other.m_profile)
        {
        }

        Profile::Profile(Profile &&other) noexcept : m_collection(other.m_collection), m_profile(other.m_profile)
        {
            other.m_collection = nullptr;
            other.m_profile = nullptr;
        }

        Profile &Profile::operator=(const Profile &other) noexcept
        {
            if (this != &other)
            {
                aws_profile_collection_acquire(other.m_collection);
                aws_profile_collection_release(m_collection);
                m_collection = other.m_collection;
                m_profile = other.m_profile;
            }
            return *this;
        }

        Profile &Profile::operator=(Profile &&other) noexcept
        {
            if (this != &other)
            {
                aws_profile_collection_release(m_collection);
                m_collection = other.m_collection;
                m_profile = other.m_profile;
                other.m_collection = nullptr;
                other.m_profile = nullptr;
            }
            return *this;
        }

        Profile::~Profile() noexcept
        {
            aws_profile_collection_release(m_collection);
        }

        bool Profile::HasProperty(ByteCursor name) const noexcept
        {
            return FindProperty(m_profile, name, ApiAllocator()) != nullptr;
        }

        Optional<String> Profile::GetProperty(ByteCursor name) const noexcept
        {
            const aws_profile_property *property = FindProperty(m_profile, name, ApiAllocator());
            if (!property)
            {
                return {};
            }

            return CopyString(aws_profile_property_get_value(property), ApiAllocator());
        }

        Optional<String> Profile::GetSubProperty(ByteCursor propertyName, ByteCursor subPropertyName) const noexcept
        {
            const aws_profile_property *property = FindProperty(m_profile, propertyName, ApiAllocator());
            if (!property)
            {
                return {};
            }

            aws_string *name = aws_string_new_from_cursor(ApiAllocator(), &subPropertyName);
            if (!name)
            {
                return {};
            }

            const aws_string *value = aws_profile_property_get_sub_property(property, name);
            aws_string_destroy(name);
            if (!value)
            {
                return {};
            }

            return CopyString(value, ApiAllocator());
        }

        ProfileCollection::ProfileCollection(aws_profile_collection *collection) noexcept
            : m_collection(collection, aws_profile_collection_release)
        {
        }

        std::shared_ptr<ProfileCollection> ProfileCollection::CreateFromFile(
            ByteCursor filePath,
            ProfileSourceType source,
            Allocator *allocator) noexcept
        {
            aws_string *path = aws_string_new_from_cursor(allocator, &filePath);
            if (!path)
            {
                return nullptr;
            }

            aws_profile_collection *collection =
                aws_profile_collection_new_from_file(allocator, path, ToProfileSourceType(source));
            aws_string_destroy(path);
            return collection ? MakeShared<ProfileCollection>(allocator, collection) : nullptr;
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

            return merged ? MakeShared<ProfileCollection>(allocator, merged) : nullptr;
        }

        std::shared_ptr<ProfileCollection> ProfileCollection::CreateFromBuffer(
            ByteCursor contents,
            ProfileSourceType source,
            Allocator *allocator) noexcept
        {
            aws_byte_buf buffer = aws_byte_buf_from_array(contents.ptr, contents.len);
            aws_profile_collection *collection =
                aws_profile_collection_new_from_buffer(allocator, &buffer, ToProfileSourceType(source));
            return collection ? MakeShared<ProfileCollection>(allocator, collection) : nullptr;
        }

        Optional<Profile> ProfileCollection::GetProfile(ByteCursor name) const noexcept
        {
            return GetSection(ProfileSectionType::Profile, name);
        }

        Optional<Profile> ProfileCollection::GetSection(ProfileSectionType type, ByteCursor name) const noexcept
        {
            aws_string *sectionName = aws_string_new_from_cursor(ApiAllocator(), &name);
            if (!sectionName)
            {
                return {};
            }

            const aws_profile *section =
                aws_profile_collection_get_section(m_collection.get(), ToProfileSectionType(type), sectionName);
            aws_string_destroy(sectionName);
            if (!section)
            {
                return {};
            }

            return Profile(m_collection.get(), section);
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

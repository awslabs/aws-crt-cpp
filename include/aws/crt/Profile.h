#pragma once

/**
 * Copyright Amazon.com, Inc. or its affiliates. All Rights Reserved.
 * SPDX-License-Identifier: Apache-2.0.
 */

#include <aws/crt/Exports.h>
#include <aws/crt/Types.h>

#include <memory>

struct aws_profile;
struct aws_profile_collection;

namespace Aws
{
    namespace Crt
    {
        /**
         * Which file format a profile source uses.
         */
        enum class ProfileSourceType
        {
            Config,
            Credentials,
        };

        /**
         * Section kinds in a config file: [profile name], [sso-session name] and [services name].
         */
        enum class ProfileSectionType
        {
            Profile,
            SsoSession,
            Services,
        };

        /**
         * File locations for ProfileCollection::CreateFromFiles.
         */
        struct AWS_CRT_CPP_API ProfileCollectionConfig
        {
            ProfileCollectionConfig() noexcept;

            /**
             * (Optional) Config file path. If empty, uses AWS_CONFIG_FILE or ~/.aws/config.
             */
            ByteCursor ConfigFileNameOverride;

            /**
             * (Optional) Credentials file path. If empty, uses AWS_SHARED_CREDENTIALS_FILE or ~/.aws/credentials.
             */
            ByteCursor CredentialsFileNameOverride;
        };

        /**
         * One section of a ProfileCollection. Keeps its collection alive, so it is safe to use after the
         * ProfileCollection that returned it is gone.
         */
        class AWS_CRT_CPP_API Profile final
        {
          public:
            /**
             * @return the section name, such as "default" for [default] or [profile default].
             */
            String GetName() const;

            /**
             * @return true if the section has a property with this name.
             */
            bool HasProperty(ByteCursor name) const noexcept;

            /**
             * @return the property value, or an empty Optional if the property is not set.
             */
            Optional<String> GetProperty(ByteCursor name) const noexcept;

            /**
             * @return the value of a nested property (such as max_concurrent_requests under s3), or an empty
             * Optional if either name is not set.
             */
            Optional<String> GetSubProperty(ByteCursor propertyName, ByteCursor subPropertyName) const noexcept;

            /**
             * @return every property name and value, with the same values as GetProperty.
             */
            Map<String, String> GetProperties() const;

            /**
             * @return every sub property name and value of the property, or an empty map if it has none.
             */
            Map<String, String> GetSubProperties(ByteCursor propertyName) const;

          private:
            friend class ProfileCollection;

            Profile(aws_profile_collection *collection, const aws_profile *profile) noexcept;

            ScopedResource<aws_profile_collection> m_collection;
            const aws_profile *m_profile;
        };

        /**
         * Parsed AWS config and credentials files.
         */
        class AWS_CRT_CPP_API ProfileCollection final
        {
          public:
            /**
             * Parses one file. Does not merge, so do not pass the result to a credentials provider.
             *
             * @return the collection, or nullptr if the file cannot be read or parsed.
             */
            static std::shared_ptr<ProfileCollection> CreateFromFile(
                ByteCursor filePath,
                ProfileSourceType source,
                Allocator *allocator = ApiAllocator()) noexcept;

            /**
             * Parses the config and credentials files and merges them. Credentials file values win.
             *
             * @return the merged collection, or nullptr on failure.
             */
            static std::shared_ptr<ProfileCollection> CreateFromFiles(
                const ProfileCollectionConfig &config = ProfileCollectionConfig(),
                Allocator *allocator = ApiAllocator()) noexcept;

            /**
             * Parses file contents held in memory.
             *
             * @return the collection, or nullptr if the contents cannot be parsed.
             */
            static std::shared_ptr<ProfileCollection> CreateFromBuffer(
                ByteCursor contents,
                ProfileSourceType source,
                Allocator *allocator = ApiAllocator()) noexcept;

            /**
             * Merges two parsed collections without reading the files again. Credentials values win.
             * Either one can be null, for example when the credentials file does not exist.
             *
             * @return the merged collection, or nullptr on failure.
             */
            static std::shared_ptr<ProfileCollection> CreateFromMerge(
                const std::shared_ptr<ProfileCollection> &config,
                const std::shared_ptr<ProfileCollection> &credentials,
                Allocator *allocator = ApiAllocator()) noexcept;

            /**
             * @return the [profile name] section, or an empty Optional if it does not exist.
             */
            Optional<Profile> GetProfile(ByteCursor name) const noexcept;

            /**
             * @return the section of this type and name, or an empty Optional if it does not exist.
             */
            Optional<Profile> GetSection(ProfileSectionType type, ByteCursor name) const noexcept;

            /**
             * @return every section of this type, in no particular order.
             */
            Vector<Profile> GetSections(ProfileSectionType type) const;

            /**
             * @return overrideName if set, otherwise AWS_PROFILE, otherwise "default".
             */
            static String ResolveProfileName(
                ByteCursor overrideName = ByteCursor{0, nullptr},
                Allocator *allocator = ApiAllocator()) noexcept;

            /// @private
            /// Takes ownership of an already-created handle.
            explicit ProfileCollection(aws_profile_collection *collection) noexcept;

            /// @private
            aws_profile_collection *GetUnderlyingHandle() const noexcept { return m_collection.get(); }

          private:
            ScopedResource<aws_profile_collection> m_collection;
        };
    } // namespace Crt
} // namespace Aws

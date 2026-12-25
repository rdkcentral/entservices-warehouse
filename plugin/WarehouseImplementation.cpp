/**
* If not stated otherwise in this file or this component's LICENSE
* file the following copyright and licenses apply:
*
* Copyright 2025 RDK Management
*
* Licensed under the Apache License, Version 2.0 (the "License");
* you may not use this file except in compliance with the License.
* You may obtain a copy of the License at
*
* http://www.apache.org/licenses/LICENSE-2.0
*
* Unless required by applicable law or agreed to in writing, software
* distributed under the License is distributed on an "AS IS" BASIS,
* WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
* See the License for the specific language governing permissions and
* limitations under the License.
**/

#include "WarehouseImplementation.h"

#include <algorithm>
#include <fstream>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cstdlib>
#include "secure_wrapper.h"
#include <regex.h>
#include <regex>
#include <time.h>
#include <sstream>

#if defined(USE_IARMBUS) || defined(USE_IARM_BUS)
#include "UtilsIarm.h"
#include "sysMgr.h"
#endif

#include "UtilsCStr.h"
#include "UtilsJsonRpc.h"
#include "UtilsString.h"
#include "UtilsfileExists.h"
#include "UtilsgetFileContent.h"
#define WAREHOUSE_HOSTCLIENT_NAME1_RFC_PARAM    "Device.DeviceInfo.X_RDKCENTRAL-COM_RFC.CommonProperties.WarehouseHost.CName1"
#define WAREHOUSE_HOSTCLIENT_NAME2_RFC_PARAM    "Device.DeviceInfo.X_RDKCENTRAL-COM_RFC.CommonProperties.WarehouseHost.CName2"
#define WAREHOUSE_HOSTCLIENT_TAIL_RFC_PARAM     "Device.DeviceInfo.X_RDKCENTRAL-COM_RFC.CommonProperties.WarehouseHost.CNameTail"

#define HOSTS_FILE "/etc/warehouseHosts.conf"

#define DEVICE_INFO_SCRIPT "sh /lib/rdk/getDeviceDetails.sh read"
#define VERSION_FILE_NAME "/version.txt"
#define CUSTOM_DATA_FILE "/lib/rdk/wh_api_5.conf"

#define LIGHT_RESET_SCRIPT "/opt/netflix/* SD_CARD_MOUNT_PATH/netflix/* XDG_DATA_HOME/* XDG_CACHE_HOME/* XDG_CACHE_HOME/../.sparkStorage/ /opt/QT/home/data/* /opt/hn_service_settings.conf /opt/apps/common/proxies.conf /opt/persistent/rdkservicestore"
#define INTERNAL_RESET_SCRIPT "rm -rf /opt/drm /opt/www/whitebox /opt/www/authService && /rebootNow.sh -s WarehouseService &"

#define FRONT_PANEL_NONE -1
#define FRONT_PANEL_INPROGRESS 1
#define FRONT_PANEL_FAILED 3
#define FRONT_PANEL_INTERVAL 5000

#define WAREHOUSE_PASSPHRASE_FILE "/opt/secure/warehouse_passphrase"

static const char WAREHOUSE_RESET_FLAG_FILE[] = "/opt/.rebootFlag";
static const int READ_BUFFER_SZ = 1024;
static const int MAX_LOG_SIZE = 128;

namespace Utils {
std::string formatIARMResult(IARM_Result_t result)
{
    switch (result) {
    case IARM_RESULT_SUCCESS:       return std::string("IARM_RESULT_SUCCESS [success]");
    case IARM_RESULT_INVALID_PARAM: return std::string("IARM_RESULT_INVALID_PARAM [invalid input parameter]");
    case IARM_RESULT_INVALID_STATE: return std::string("IARM_RESULT_INVALID_STATE [invalid state encountered]");
    case IARM_RESULT_IPCCORE_FAIL:  return std::string("IARM_RESULT_IPCORE_FAIL [underlying IPC failure]");
    case IARM_RESULT_OOM:           return std::string("IARM_RESULT_OOM [out of memory]");
    default:
        std::ostringstream tmp;
        tmp << result << " [unknown IARM_Result_t]";
        return tmp.str();
    }
}
bool isFileExistsAndOlderThen(const char* pFileName, long age = -1)
{
    struct stat fileStat;
    int res = stat(pFileName, &fileStat);
    if (0 != res)
        return false;

    if (-1 == age)
        return true;

    // Coverity Fix: ID 598, 599 - Y2038: time_t and difftime usage for file age calculation
    time_t currentTime = time(nullptr);

    time_t modifiedSecondsAgo = difftime(currentTime, fileStat.st_mtime);

    return modifiedSecondsAgo > age;
}
}

namespace WPEFramework
{
    namespace Plugin
    {
        // Opens once with no symlink following, then validates the opened descriptor:
        // regular file, trusted owner, and none of the forbidden permission bits.
        static int openTrustedFile(const char* path, mode_t requiredBits, mode_t forbiddenBits, const char* testUidEnv)
        {
#ifdef WAREHOUSE_SECURITY_TEST_PATHS
            // Test builds run unprivileged: trust the runner's uid unless a test overrides it.
            const char* uidOverride = std::getenv(testUidEnv);
            const uid_t trustedUid = uidOverride ? static_cast<uid_t>(std::strtoul(uidOverride, nullptr, 10)) : geteuid();
#else
            const uid_t trustedUid = 0;
#endif
            if (!path) return -1;
            const int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
            if (fd < 0) return -1;
            struct stat info;
            if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_uid != trustedUid
                || (info.st_mode & requiredBits) != requiredBits || (info.st_mode & forbiddenBits) != 0)
            {
                close(fd);
                return -1;
            }
            return fd;
        }

        static bool readTrustedFile(const char* path, mode_t requiredBits, mode_t forbiddenBits, const char* testUidEnv, size_t limit, std::string& out)
        {
            const int fd = openTrustedFile(path, requiredBits, forbiddenBits, testUidEnv);
            if (fd < 0) return false;
            out.clear();
            char buf[256];
            ssize_t count;
            while ((count = read(fd, buf, sizeof(buf))) > 0 && out.size() <= limit)
                out.append(buf, static_cast<size_t>(count));
            close(fd);
            return count == 0 && out.size() <= limit;
        }

        static bool readPassphraseFromFile(std::string& passphrase)
        {
            const char* path = WAREHOUSE_PASSPHRASE_FILE;
#ifdef WAREHOUSE_SECURITY_TEST_PATHS
            // Compiled only into test builds; never accept path overrides on devices.
            path = std::getenv("WAREHOUSE_TEST_PASSPHRASE_FILE");
#endif
            std::string content;
            // Owner-read only; anything else (group/other access, write, exec) is untrusted.
            if (!readTrustedFile(path, S_IRUSR, 07777 & ~S_IRUSR, "WAREHOUSE_TEST_TRUSTED_UID", 4096, content)) return false;
            passphrase = content.substr(0, content.find('\n'));
            /* Strip trailing whitespace/newline */
            while (!passphrase.empty() &&
                   (passphrase.back() == '\r' || passphrase.back() == ' ' || passphrase.back() == '\t'))
            {
                passphrase.pop_back();
            }
            return !passphrase.empty();
        }

        // Fails closed unless exactly one imagename entry is present and non-empty.
        static bool readImageIsProd(bool& isProd)
        {
            const char* path = VERSION_FILE_NAME;
#ifdef WAREHOUSE_SECURITY_TEST_PATHS
            path = std::getenv("WAREHOUSE_TEST_VERSION_FILE");
#endif
            std::string content;
            // Metadata must not be writable by anyone but its trusted owner.
            if (!readTrustedFile(path, 0, S_IWGRP | S_IWOTH, "WAREHOUSE_TEST_VERSION_TRUSTED_UID", 65536, content)) return false;
            std::istringstream stream(content);
            std::string line, value;
            int entries = 0;
            while (std::getline(stream, line))
            {
                if (line.compare(0, 10, "imagename:") != 0) continue;
                ++entries;
                value = line.substr(10);
            }
            const size_t first = value.find_first_not_of(" \t\r");
            if (entries != 1 || first == std::string::npos) return false;
            value = value.substr(first, value.find_last_not_of(" \t\r") - first + 1);
            // Accept only a plain identifier; anything else cannot be positively classified.
            for (const char c : value)
                if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) && c != '_' && c != '-' && c != '.' && c != '+') return false;
            std::transform(value.begin(), value.end(), value.begin(),
                           [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
            isProd = value.find("PROD") != std::string::npos;
            return true;
        }

        static bool secretEquals(const std::string& a, const std::string& b)
        {
            unsigned char diff = a.size() == b.size() ? 0 : 1;
            const size_t n = std::max(a.size(), b.size());
            for (size_t i = 0; i < n; ++i)
                diff |= static_cast<unsigned char>((i < a.size() ? a[i] : 0) ^ (i < b.size() ? b[i] : 0));
            return diff == 0;
        }

        SERVICE_REGISTRATION(WarehouseImplementation, 1, 0);
        WarehouseImplementation* WarehouseImplementation::_instance = nullptr;
    
        WarehouseImplementation::WarehouseImplementation() : 
        _adminLock() 
        {
            LOGINFO("Create WarehouseImplementation Instance");

            WarehouseImplementation::_instance = this;
            InitializeIARM();
            LOGWARN ("WarehouseImplementation::Constructor finished line:%d", __LINE__);
        }

        WarehouseImplementation::~WarehouseImplementation()
        {
            if (m_resetThread.get().joinable())
                m_resetThread.get().join();

            WarehouseImplementation::_instance = nullptr;
            DeinitializeIARM();
            LOGWARN ("WarehouseImplementation::Destructor finished line:%d", __LINE__);
        }

        Core::hresult WarehouseImplementation::Register(Exchange::IWarehouse::INotification *notification)
        {
            ASSERT (nullptr != notification);

            _adminLock.Lock();

            // Make sure we can't register the same notification callback multiple times
            if (std::find(_warehouseNotification.begin(), _warehouseNotification.end(), notification) == _warehouseNotification.end())
            {
                _warehouseNotification.push_back(notification);
                notification->AddRef();
            }
            else
            {
                LOGERR("same notification is registered already");
            }

            _adminLock.Unlock();

            return Core::ERROR_NONE;
        }

        Core::hresult WarehouseImplementation::Unregister(Exchange::IWarehouse::INotification *notification )
        {
            Core::hresult status = Core::ERROR_GENERAL;

            ASSERT (nullptr != notification);

            _adminLock.Lock();

            // we just unregister one notification once
            auto itr = std::find(_warehouseNotification.begin(), _warehouseNotification.end(), notification);
            if (itr != _warehouseNotification.end())
            {
                (*itr)->Release();
                _warehouseNotification.erase(itr);
                status = Core::ERROR_NONE;
            }
            else
            {
                LOGERR("notification not found");
            }

            _adminLock.Unlock();

            return status;
        }

        void WarehouseImplementation::InitializeIARM()
        {
            Utils::IARM::init();
        }

        void WarehouseImplementation::DeinitializeIARM()
        {
        }

        void WarehouseImplementation::ResetDone(bool success, string error)
        {
            JsonObject params;
            params["success"] = success;
            params["error"] = error;
            dispatchEvent(WAREHOUSE_EVT_RESET_DONE, params);
        }

#if defined(USE_IARMBUS) || defined(USE_IARM_BUS)
        static void WareHouseResetIARM(WarehouseImplementation *wh, bool suppressReboot, const string& resetType)
        {
            IARM_Result_t err = IARM_RESULT_IPCCORE_FAIL;
            uint32_t ret = Core::ERROR_GENERAL;
            string error = "";
            bool success = false;
            bool isWareHouse = false;
            if (NULL == WarehouseImplementation::_instance) {
                return;
            }
            if (resetType.compare("COLD") == 0)
            {
                LOGINFO("%s reset...", resetType.c_str());
                ret = WarehouseImplementation::_instance->processColdFactoryReset();
                 if (ret == Core::ERROR_NONE) {
                    LOGINFO("%s reset... success.", resetType.c_str());
                    success = true;
                }
                else {
                    error = "Reset failed";
                }
            }
            else if (resetType.compare("FACTORY") == 0)
            {
                LOGINFO("%s reset...", resetType.c_str());
                ret = WarehouseImplementation::_instance->processFactoryReset();
                 if (ret == Core::ERROR_NONE) {
                    LOGINFO("%s reset... success.", resetType.c_str());
                    success = true;
                }
                else {
                    error = "Reset failed";
                }
            }
            else if (resetType.compare("USERFACTORY") == 0)
            {
                LOGINFO("%s reset...", resetType.c_str());
                ret = WarehouseImplementation::_instance->processUserFactoryReset();
                 if (ret == Core::ERROR_NONE) {
                    LOGINFO("%s reset... success.", resetType.c_str());
                    success = true;
                }
                else {
                    error = "Reset failed";
                }
            }
            else if (resetType.compare("WAREHOUSE_CLEAR") == 0)
            {
                LOGINFO("%s reset...", resetType.c_str());
                ret = suppressReboot ?  WarehouseImplementation::_instance->processWHClearNoReboot(): WarehouseImplementation::_instance->processWHClear();
                if (ret == Core::ERROR_NONE) {
                    isWareHouse = true;
                    LOGINFO("%s reset... success.", resetType.c_str());
                }
                else {
                    error = "Reset failed";
                }
            }
            else // WAREHOUSE
            {
                LOGINFO("WAREHOUSE reset...");
                ret = suppressReboot ?  WarehouseImplementation::_instance->processWHResetNoReboot(): WarehouseImplementation::_instance->processWHReset();
                if (ret == Core::ERROR_NONE) {
                    isWareHouse = true;
                }
                else {
                    error = "Reset failed";
                }
            }

            bool ok = true;

            // If SuppressReboot is false ie device is rebooted, IARMBus daemon will also be stopped.
            // So cannot rely on return value from IARM_Bus_Call above.
            // Hence checking for status only when SuppressReboot is true.
            if(suppressReboot)
            {
                ok = ((err == IARM_RESULT_SUCCESS)|| (ret == Core::ERROR_NONE));
            }

            if (true == isWareHouse && true == suppressReboot) {
                JsonObject params;
                success = ok;
                if (!ok)
                {
                    LOGWARN("%s", C_STR(Utils::formatIARMResult(err)));
                    error = "Reset failed";
                }
                params["success"] = success;
                params["error"] = error;
                string json;
                params.ToString(json);
                LOGINFO("Notify %s %s\n", "ResetDone", json.c_str());
                WarehouseImplementation::_instance->ResetDone(success,error.c_str());
            }
        }
#endif
        
        Core::hresult WarehouseImplementation::InternalReset(const string& passPhrase, WarehouseSuccessErr& successErr)
        {
            LOGINFO("");

            /* SECURITY: check PROD status first — PROD builds must never allow
             * internalReset regardless of passphrase */
            bool isProd = true;
            const bool imageVerified = readImageIsProd(isProd);

            if (!imageVerified)
            {
                successErr.success = false;
                successErr.error = "PROD status cannot be verified; operation rejected";
                return Core::ERROR_NONE;
            }

            if (isProd)
            {
                LOGWARN("InternalReset rejected: PROD build");
                successErr.success = false;
                successErr.error = "version is PROD";
                return Core::ERROR_NONE;
            }

            /* SECURITY: read the expected passphrase from a restricted file
             * instead of comparing against a hardcoded string compiled into
             * the binary.  The file (/opt/secure/warehouse_passphrase) must
             * be provisioned by the platform with appropriate permissions
             * (e.g. root-read-only). If the file is absent or empty the
             * operation is unconditionally rejected. */
            std::string expectedPassphrase;
            if (!readPassphraseFromFile(expectedPassphrase))
            {
                LOGERR("InternalReset rejected: passphrase configuration unavailable");
                successErr.success = false;
                successErr.error = "passphrase configuration unavailable";
                return Core::ERROR_NONE;
            }

            if (passPhrase.empty() || !secretEquals(passPhrase, expectedPassphrase))
            {
                successErr.success = false;
                successErr.error = "incorrect pass phrase";
                return Core::ERROR_NONE;
            }

#if defined(USE_IARMBUS) || defined(USE_IARM_BUS)
            std::string error = "";
            int return_value = v_secure_system("rm -rf /opt/drm /opt/www/whitebox /opt/www/authService && /rebootNow.sh -s WarehouseService &");
            bool ok = return_value == 0;
            successErr.success = ok;
            if (!ok)
                // Coverity Fix: ID 68 - COPY_INSTEAD_OF_MOVE: Use std::move for assignment
                successErr.error = std::move(error);
#else
            successErr.success = false;
            successErr.error = "No IARMBUS";
#endif
            return Core::ERROR_NONE;
        }
        
        Core::hresult WarehouseImplementation::IsClean(const int age, bool &clean, IStringIterator*& files, bool &success, string& error)
        {
            LOGINFO("");
            std::list<string> list;
            std::ifstream customDataFile(CUSTOM_DATA_FILE);
            
            if(!customDataFile)
            {
                LOGERR("Can't open file %s", CUSTOM_DATA_FILE);
                error = "Can't open file " CUSTOM_DATA_FILE;
                success = false;
                clean = false;
                list.push_back("");
                files = (Core::Service<RPC::StringIterator>::Create<RPC::IStringIterator>(list));
                return Core::ERROR_NONE;
            }
            
            std::list<std::string> listPathsToRemove;
            for( std::string line; getline( customDataFile, line ); )
            {
                Utils::String::trim(line);
                if (line.length() > 0)
                {
                    char firstChar = line[0];
                    if (firstChar != '#' && firstChar != '[' && line.substr(0, 2) != ". ")
                        listPathsToRemove.emplace_back(line);
                }
            }

            customDataFile.close();
            
            if (listPathsToRemove.size() == 0)
            {
                LOGERR("file %s doesn't have any lines with paths", CUSTOM_DATA_FILE );
                error = "file " CUSTOM_DATA_FILE " doesn't have any lines with paths";
                success = false;
                clean = false;
                list.push_back("");
                files = (Core::Service<RPC::StringIterator>::Create<RPC::IStringIterator>(list));
                return Core::ERROR_NONE;
            }
            
            int totalPathsCounter = 0;
            for(auto &path : listPathsToRemove)
            {
                // if script's variable in path is empty, then skip it
                if (path.find('$') != std::string::npos)
                {
                    std::string variable;
                    std::regex pattern("\\$([^$\\{\\}\\/]*)");
                    std::smatch matches;

                    if (std::regex_search(path, matches, pattern))
                    {
                        variable = matches[1].str();
                        LOGINFO("Extracted variable '%s' ", variable.c_str());
                        Utils::String::trim(variable);
                    }
                    else
                    {
                         LOGERR("Variable extraction failed");
                    }

                    std::string value;
                    if (variable.length() > 0)
                    {
                        const char* filename = "/etc/device.properties";
                        std::string propertyName = variable;

                        if (Utils::readPropertyFromFile(filename, propertyName, value))
                        {
                            Utils::String::trim(value);
                        }
                        else
                        {
                            LOGERR("Property value is empty");
                        }
                    }

                    if (value.length() == 0)
                    {
                        LOGWARN("path %d '%s' hasn't been tested, due to the empty value of '%s'", ++totalPathsCounter, path.c_str(), variable.c_str());
                        continue;
                    }

                    LOGINFO("variable '%s' has value '%s'", variable.c_str(), value.c_str());
                }

                if (std::find_if(path.begin(), path.end(), [](char c) { return c == '$' || c == '*' || c == '?' || c == '+'; } ) != path.end())
                {
                    std::list<std::string> exclusions;

                    if (path.find('|') != string::npos)
                    {
                        size_t last = 0, next = 0;
                        while ((next = path.find('|', last)) != string::npos)
                        {
                            std::string s = path.substr(last, next - last);
                            Utils::String::trim(s);
                            if (s.length() > 0)
                                // Coverity Fix: IDs 69-70 - COPY_INSTEAD_OF_MOVE: Use std::move when adding to vector
                                exclusions.push_back(std::move(s));
                            last = next + 1;
                        }
                        std::string s = path.substr(last, next - last);
                        Utils::String::trim(s);
                        if (s.length() > 0)
                            exclusions.push_back(std::move(s));
                        path = exclusions.front();
                    }

                    // allow search recursively if path ends by '/*[|...]', otherwise, for cases like /*.ini, searching process will be done only by given path
                    std::string result;
                    // Coverity Fix: ID 532 - PW.PARAMETER_HIDDEN: Renamed to avoid shadowing parameter
                    const char* inputStr =  path.c_str();
                    const char* filePath = "/etc/device.properties";
                    std::string inputPath = path;

                    // Coverity Fix: ID 532 - PW.PARAMETER_HIDDEN: Renamed local variable to avoid hiding function parameter
                    bool expandSuccess = Utils::ExpandPropertiesInString(inputStr, filePath, inputPath);
                    if(!expandSuccess)
                    {
                        LOGERR("Path String Expansion failed.\n");
                    }
                    else
                    {
                        LOGINFO("Expanded String:  %s\n ", inputPath.c_str());
                    }

                    int maxDepth = 1;
                    int mindepth = 1;
                    if (inputPath.find("/*", path.length() - 2) != std::string::npos)
                        maxDepth = 0;
                    if (Utils::searchFiles(inputPath, maxDepth, mindepth, exclusions,result))
                    {
                        LOGINFO("searchResult is %s ", result.c_str());
                        Utils::String::trim(result);
                    }
                    else
                    {
                        LOGERR("Error: %s", result.c_str());
                    }
                    
                    totalPathsCounter++;
                    if (result.length() > 1)
                    {
                        std::stringstream ss(result);
                        std::string line;
                        while(getline( ss, line, '\n' ))
                        {
                            if (age > -1)
                            {
                                bool objectExists = Utils::isFileExistsAndOlderThen(line.c_str(), (long)age);
                                if (objectExists)
                                    list.push_back(line);

                                std::string strAge = std::to_string(age) + " seconds";
                                LOGINFO("object by path %d: '%s' : '%s' %s", totalPathsCounter, path.c_str(), line.c_str()
                                        , objectExists
                                        ? (std::string("exists and was modified more than ") + strAge + " ago").c_str()
                                        : (std::string("doesn't exist or was modified in ") + strAge).c_str());
                            }
                            else
                            {
                                list.push_back(line);
                                LOGINFO("object by path %d: '%s' : '%s' exists", totalPathsCounter, path.c_str(), line.c_str());
                            }
                        }
                    }
                    else
                        LOGINFO("objects by path %d: '%s' don't exist", totalPathsCounter, path.c_str());
                }
                else
                {
                    bool objectExists = Utils::isFileExistsAndOlderThen(path.c_str(), (long)age);
                    if (objectExists)
                        list.push_back(path);

                    totalPathsCounter++;
                    if (age > -1)
                    {
                        std::string strAge = std::to_string(age) + " seconds";
                        LOGINFO("object by path %d: '%s' %s", totalPathsCounter, path.c_str()
                                , objectExists
                                ? (std::string("exists and was modified more than ") + strAge + " ago").c_str()
                                : (std::string("doesn't exist or was modified in ") + strAge).c_str());
                    }
                    else
                        LOGINFO("object by path %d: '%s' %s", totalPathsCounter, path.c_str(), objectExists ? "exists" : "doesn't exist");
                }
            }

            LOGINFO("checked %d paths, found %d objects", totalPathsCounter, (int)list.size());    
            clean = list.empty();
            if (clean)
            {
                list.push_back("");
            }
            success = true;
            files = (Core::Service<RPC::StringIterator>::Create<RPC::IStringIterator>(list));
            return Core::ERROR_NONE;
        }
        
        Core::hresult WarehouseImplementation::LightReset(WarehouseSuccessErr& successErr)
        {
            LOGINFO("");

#if defined(USE_IARMBUS) || defined(USE_IARM_BUS)

            std::string script(LIGHT_RESET_SCRIPT);
            regex_t rx;
            int regcomp_result = regcomp(&rx, "(\\s+)([A-Z_][0-9A-Z_]*)(\\S*)", REG_EXTENDED);
            if (regcomp_result != 0)
            {
                LOGERR("regcomp failed with error code %d", regcomp_result);
            }
            else
            {
                regmatch_t rm[4];

                int pos = 0;
                while (regexec(&rx, script.c_str() + pos, 4, rm, 0) == REG_NOERROR)
                {
                    std::string var = script.substr(pos + rm[2].rm_so, rm[2].rm_eo - rm[2].rm_so);
                    std::string replace;
                    const char *envVar = getenv(var.c_str());
                    string scmp;

                    if ("SD_CARD_MOUNT_PATH" == var && (!envVar || 0 == *envVar))
                    {
                        /*getting the mount path from function if unable to get from env variables*/
                        if (getSDCardMountPath(scmp) == true)
                        {
                            scmp.erase(0, scmp.find_first_not_of(" \n\r\t"));
                            scmp.erase(scmp.find_last_not_of(" \n\r\t") + 1);
                            envVar = scmp.c_str();
                        }
                        else
                        {
                            LOGWARN("failed to get SD_CARD_MOUNT_PATH");
                        }
                    }

                    if (envVar && *envVar)
                    {
                        replace += envVar;
                        replace += script.substr(pos + rm[3].rm_so, rm[3].rm_eo - rm[3].rm_so);
                        if (replace.size() > 0)
                        {
                            if ('/' == replace[0])
                            {
                                size_t nr = replace.find_first_not_of('/');
                                if (string::npos != nr && '*' != replace[nr]) // Check if that is not root dir
                                    replace = script.substr(pos + rm[1].rm_so, rm[1].rm_eo - rm[1].rm_so) + replace;
                                else 
                                    replace = "";
                            }
                            else
                                replace = script.substr(pos + rm[1].rm_so, rm[1].rm_eo - rm[1].rm_so) + replace;
                        }
                    }
                    script.replace(pos + rm[0].rm_so, rm[0].rm_eo - rm[0].rm_so, replace);
                    pos += rm[0].rm_so + replace.size();
                }

                regfree(&rx);
            }
            LOGWARN("lightReset: %s", script.c_str());

            std::string error = "";
            int return_value = v_secure_system("sh -c 'rm -rf " LIGHT_RESET_SCRIPT "'");
            bool ok = return_value == 0;

            if (remove("/opt/secure/persistent/rdkservicestore") != 0)
            {
                LOGWARN("Failed to remove /opt/secure/persistent/rdkservicestore");
            }

            successErr.success = ok;
            if (ok)
            {
                LOGWARN("lightReset succeeded");
            }
            else
            {
                LOGERR("lightReset failed. %s", error.c_str());
                // Coverity Fix: ID 71 - COPY_INSTEAD_OF_MOVE: Use std::move for assignment
                successErr.error = std::move(error);
            }
#else
            LOGERR("lightReset failed: No IARMBUS");
            successErr.success = false;
            successErr.error = "No IARMBUS";
#endif
            return Core::ERROR_NONE;
        }
        
        Core::hresult WarehouseImplementation::ResetDevice(const bool suppressReboot, const string& resetType, WarehouseSuccessErr& successErr)
        {
            LOGINFO("");
#if defined(USE_IARMBUS) || defined(USE_IARM_BUS)
            LOGWARN("Received request to reset device");

            try
            {
                if (m_resetThread.get().joinable())
                    m_resetThread.get().join();

                m_resetThread = Utils::ThreadRAII(std::thread(WareHouseResetIARM, this, suppressReboot, resetType));
            }
            catch(const std::system_error& e)
            {
                LOGERR("system_error exception in thread join %s", e.what());
                successErr.success = false;
                successErr.error = "exception in submitting request";
                if (WarehouseImplementation::_instance)
                    WarehouseImplementation::_instance->ResetDone(successErr.success, successErr.error.c_str());
            }
            catch(const std::exception& e)
            {
                LOGERR("exception in thread join %s", e.what());
                successErr.success = false;
                successErr.error = "exception in submitting request";
                if (WarehouseImplementation::_instance)
                    WarehouseImplementation::_instance->ResetDone(successErr.success, successErr.error.c_str());
            }
#else
            successErr.success = false;
            successErr.error = "exception in submitting request";
            if (WarehouseImplementation::_instance)
                WarehouseImplementation::_instance->ResetDone(successErr.success, successErr.error.c_str());
#endif
            successErr.success = true;
            return Core::ERROR_NONE;
        }

        void WarehouseImplementation::dispatchEvent(Event event, const JsonObject &params)
        {
            Core::IWorkerPool::Instance().Submit(Job::Create(this, event, params));
        }

        void WarehouseImplementation::Dispatch(Event event, const JsonObject &params)
        {
            _adminLock.Lock();
        
            std::list<Exchange::IWarehouse::INotification*>::const_iterator index(_warehouseNotification.begin());
        
            switch(event)
            {
                case WAREHOUSE_EVT_RESET_DONE:
                    while (index != _warehouseNotification.end()) 
                    {
                        bool success = params["success"].Boolean();
                        string error = params["error"].String();
                        (*index)->ResetDone(success,error);
                        ++index;
                    }
                    break;
 
                default:
                    LOGWARN("Event[%u] not handled", event);
                    break;
            }
            _adminLock.Unlock();
        }

        uint32_t WarehouseImplementation::processColdFactoryReset()
        {
            /*Code copied from X1.. Needs modification*/
            LOGINFO("\n Reset: Processing Cold Factory Reset\n");
            fflush(stdout);
            LOGINFO(" Reset: ...Clearing data from your box before reseting \n");
            fflush(stdout);
            /*Execute the script for Cold Factory Reset*/
            v_secure_system("sh /lib/rdk/deviceReset.sh coldfactory");
            resetWarehouseRebootFlag();
            sleep(5);
            v_secure_system(" /rebootNow.sh -s PowerMgr_coldFactoryReset -o 'Rebooting the box due to Cold Factory Reset process ...'");
            return Core::ERROR_NONE;
        }

        uint32_t WarehouseImplementation::processFactoryReset()
        {
            /*Code copied from X1.. Needs modification*/
            LOGINFO("\n Reset: Processing Factory Reset\n");
            fflush(stdout);
            LOGINFO("Reset: ...Clearing data from your box before reseting \n");
            fflush(stdout);
            /*Execute the script for Factory Reset*/
            v_secure_system("sh /lib/rdk/deviceReset.sh factory");
            resetWarehouseRebootFlag();
            return Core::ERROR_NONE;
        }

        uint32_t WarehouseImplementation::processWHReset()
        {
            LOGINFO("\n Reset: Processing Ware House Reset\n");
            fflush(stdout);
            /*Execute the script for Ware House Reset*/
            resetWarehouseRebootFlag();
            std::ofstream { "/tmp/.warehouse-reset" };
            return v_secure_system("sh /lib/rdk/deviceReset.sh warehouse");
        }

        uint32_t WarehouseImplementation::processWHClear()
        {
            /*Code copied from X1.. Needs modification*/
            LOGINFO("\n Clear: Processing Ware House Clear\n");
            fflush(stdout);
            resetWarehouseRebootFlag();
            std::ofstream { "/tmp/.warehouse-clear" };
            v_secure_system("sh /lib/rdk/deviceReset.sh WAREHOUSE_CLEAR");
            return Core::ERROR_NONE;
        }

        uint32_t WarehouseImplementation::processWHClearNoReboot()
        {
            LOGINFO("\n Clear: Invoking Ware House Clear Request from APP\n");
            fflush(stdout);
            std::ofstream { "/tmp/.warehouse-clear" };
            return v_secure_system("sh /lib/rdk/deviceReset.sh WAREHOUSE_CLEAR --suppressReboot");
        }

        uint32_t WarehouseImplementation::processWHResetNoReboot()
        {
            LOGINFO("\n Reset: Invoking Ware House Reset Request from APP\n");
            fflush(stdout);
            /*Execute the script for Ware House Reset*/
            std::ofstream { "/tmp/.warehouse-reset" };
            return v_secure_system("sh /lib/rdk/deviceReset.sh warehouse --suppressReboot &");
        }

        uint32_t WarehouseImplementation::processUserFactoryReset()
        {
            LOGINFO("\n Reset: Processing User Factory Reset\n");
            fflush(stdout);
            /*Execute the script for User Factory Reset*/
            resetWarehouseRebootFlag();
            v_secure_system("sh /lib/rdk/deviceReset.sh userfactory");
            return Core::ERROR_NONE;
        }

        void WarehouseImplementation::resetWarehouseRebootFlag()
        {
            FILE *fp = fopen(WAREHOUSE_RESET_FLAG_FILE, "w");
            if (fp != NULL)
            {
                fputs("0\n", fp);
                fclose(fp);
            }
            else
            {
                LOGWARN ("WarehouseImplementation::ResetWarehouseRebootFlag failed\n");
            }
        }

        bool WarehouseImplementation::getSDCardMountPath(string& mount_path)
        {
            char buffer[READ_BUFFER_SZ];
            FILE* file = fopen("/proc/mounts", "r");
            bool found_keyword =false;

            if (file)
            {
                while (fgets(buffer, sizeof(buffer), file) != NULL)
                {
                    char *line = strstr(buffer, "mmcblk0p1");
                    char *line_end;
                    if (line != nullptr)
                    {
                        // Skip the matching string
                        while (*line && *line != ' ')
                           line++;
                        // Skip any spaces
                        while (*line == ' ')
                           line++;
                        // Terminate the string at the first space after the path
                        for (line_end = line; *line_end && *line_end != ' '; line_end++);
                        *line_end = 0;
                        mount_path = line;
                        found_keyword = true;
                        break;
                    }
                }
                fclose(file);
            }
            else
            {
                LOGERR("Failed to open /proc/mounts");
            }
            return found_keyword;
        }
    
    } // namespace Plugin
} // namespace WPEFramework

#include "editor_remote_c_api.h"

#include "editor/Profiles.hpp"
#include "editor/RemoteFile.hpp"
#include "editor/RemoteTree.hpp"

#include <cstring>
#include <memory>

namespace remote = editor::remote;

static_assert(static_cast<int>(remote::Error::UnknownHost) == CE_REMOTE_UNKNOWN_HOST);
static_assert(static_cast<int>(remote::Error::Failed) == CE_REMOTE_FAILED);
static_assert(static_cast<int>(remote::ProfileProblem::Text) == CE_PROFILE_TEXT);
static_assert(static_cast<int>(remote::Protocol::Ftp) == CE_FTP);

struct CEServers {
    remote::ProfileStore profiles;
    std::unique_ptr<remote::SecretStore> store;
    remote::Passwords passwords;
    bool readable = false;
    std::string lent;

    CEServers(const char *file, std::unique_ptr<remote::SecretStore> secrets)
        : profiles(file)
        , store(std::move(secrets))
        , passwords(*store)
        , readable(profiles.load())
    {
    }
};

struct CEServerTest {
    remote::Profile profile;
    std::string password;
    remote::CancelFlag cancel{false};
    remote::TestResult result;
};

namespace {

remote::Profile profileFrom(const CEServerProfile &from)
{
    remote::Profile out;
    out.id = from.id;
    out.name = from.name;
    out.protocol = static_cast<remote::Protocol>(from.protocol);
    out.host = from.host;
    out.port = from.port;
    out.user = from.user;
    out.path = from.path;
    out.fingerprint = from.fingerprint;
    out.passive = from.passive != 0;
    out.rememberPassword = from.remember != 0;
    return out;
}

/// Ninguna excepción cruza a C.
template <typename T, typename Work>
T guarded(T failure, Work work)
{
    try {
        return work();
    } catch (...) {
        return failure;
    }
}

}

struct CERemoteTree {
    remote::Tree tree;
    std::vector<remote::TreeRow> rows;
};

struct CERemoteLoad {
    remote::TreeLoad load;
};

struct CERemoteFile {
    remote::OpenFile file;
    std::string detail;
};

CEServers *ce_servers_open(const char *profiles_file, const char *passwords_file)
{
    return guarded<CEServers *>(nullptr, [&] {
        return new CEServers(profiles_file,
                             std::make_unique<remote::FileSecretStore>(passwords_file, remote::machineId()));
    });
}

void ce_servers_free(CEServers *servers)
{
    delete servers;
}

int ce_servers_readable(const CEServers *servers)
{
    return servers && servers->readable;
}

int ce_servers_count(const CEServers *servers)
{
    return servers ? static_cast<int>(servers->profiles.profiles().size()) : 0;
}

int ce_servers_get(const CEServers *servers, int index, CEServerProfile *out)
{
    if (!out || index < 0 || index >= ce_servers_count(servers))
        return 0;
    const remote::Profile &from = servers->profiles.profiles()[static_cast<std::size_t>(index)];
    *out = {from.id.c_str(), from.name.c_str(), static_cast<int>(from.protocol), from.host.c_str(), from.port,
            from.user.c_str(), from.path.c_str(), from.fingerprint.c_str(), from.passive, from.rememberPassword};
    return 1;
}

int ce_server_problem(const CEServerProfile *profile)
{
    return guarded<int>(CE_PROFILE_TEXT, [&] { return static_cast<int>(remote::problemWith(profileFrom(*profile))); });
}

int ce_servers_save(CEServers *servers, const CEServerProfile *profile, const char *password, char *id_out,
                    int id_size)
{
    return guarded<int>(CE_SAVE_FAILED, [&]() -> int {
        remote::Profile saved = profileFrom(*profile);
        saved.id = servers->profiles.save(saved);
        if (saved.id.empty())
            return CE_SAVE_FAILED;
        if (id_out && id_size > 0) {
            std::strncpy(id_out, saved.id.c_str(), static_cast<std::size_t>(id_size) - 1);
            id_out[id_size - 1] = '\0';
        }
        bool stored = true;
        if (password && *password)
            stored = servers->passwords.set(saved, password);
        else if (password || !saved.rememberPassword)
            stored = servers->passwords.forget(saved.id);
        return stored ? CE_SAVE_OK : CE_SAVE_PASSWORD_FAILED;
    });
}

int ce_servers_remove(CEServers *servers, const char *id)
{
    return guarded<int>(0, [&]() -> int {
        if (!servers->profiles.remove(id))
            return 0;
        servers->passwords.forget(id);
        return 1;
    });
}

const char *ce_servers_password(CEServers *servers, const char *id)
{
    return guarded<const char *>(nullptr, [&]() -> const char * {
        const remote::Profile *profile = servers->profiles.find(id);
        if (!profile)
            return nullptr;
        auto password = servers->passwords.get(*profile);
        if (!password)
            return nullptr;
        servers->lent = std::move(*password);
        return servers->lent.c_str();
    });
}

int ce_server_default_port(int protocol)
{
    return remote::defaultPort(static_cast<remote::Protocol>(protocol));
}

CEServerTest *ce_server_test_new(const CEServerProfile *profile, const char *password)
{
    return guarded<CEServerTest *>(nullptr, [&]() -> CEServerTest * {
        auto test = std::make_unique<CEServerTest>();
        test->profile = profileFrom(*profile);
        test->password = password;
        return test.release();
    });
}

int ce_server_test_run(CEServerTest *test)
{
    return guarded<int>(CE_REMOTE_FAILED, [&] {
        test->result = remote::testConnection(test->profile, test->password, test->cancel);
        return static_cast<int>(test->result.status.error);
    });
}

void ce_server_test_cancel(CEServerTest *test)
{
    if (test)
        test->cancel = true;
}

int ce_server_test_connected(const CEServerTest *test)
{
    return test->result.connected;
}

const char *ce_server_test_fingerprint(const CEServerTest *test)
{
    return test->result.fingerprint.c_str();
}

const char *ce_server_test_detail(const CEServerTest *test)
{
    return test->result.status.detail.c_str();
}

void ce_server_test_free(CEServerTest *test)
{
    delete test;
}

CERemoteTree *ce_remote_tree_new(const CEServerTest *test)
{
    return guarded<CERemoteTree *>(nullptr, [&]() -> CERemoteTree * {
        const remote::TestResult &result = test->result;
        if (!result.session)
            return nullptr;
        return new CERemoteTree{
            remote::Tree(std::make_shared<remote::Browser>(result.session), result.folder, result.entries), {}};
    });
}

void ce_remote_tree_free(CERemoteTree *tree)
{
    delete tree;
}

const char *ce_remote_tree_root(const CERemoteTree *tree)
{
    return tree->tree.root().c_str();
}

int ce_remote_tree_count(CERemoteTree *tree)
{
    return guarded<int>(0, [&] {
        tree->rows = tree->tree.rows();
        return static_cast<int>(tree->rows.size());
    });
}

int ce_remote_tree_get(const CERemoteTree *tree, int index, CERemoteRow *out)
{
    if (!out || index < 0 || index >= static_cast<int>(tree->rows.size()))
        return 0;
    const remote::TreeRow &row = tree->rows[static_cast<std::size_t>(index)];
    *out = {static_cast<int>(row.kind), row.path.c_str(), row.name.c_str(), row.depth, row.expanded};
    return 1;
}

int ce_remote_tree_expanded(const CERemoteTree *tree, const char *path)
{
    return guarded<int>(0, [&]() -> int { return tree->tree.expanded(path); });
}

int ce_remote_tree_refreshing(const CERemoteTree *tree)
{
    return guarded<int>(0, [&]() -> int { return tree->tree.refreshing(); });
}

int ce_remote_tree_toggle(CERemoteTree *tree, const char *path)
{
    return guarded<int>(0, [&]() -> int { return tree->tree.toggle(path); });
}

CERemoteLoad *ce_remote_load_new(CERemoteTree *tree, const char *folder)
{
    return guarded<CERemoteLoad *>(nullptr,
                                   [&] { return new CERemoteLoad{remote::TreeLoad(tree->tree, folder)}; });
}

int ce_remote_load_run(CERemoteLoad *load)
{
    return guarded<int>(CE_REMOTE_FAILED, [&] { return static_cast<int>(load->load.run().error); });
}

void ce_remote_load_apply(CERemoteLoad *load, CERemoteTree *tree)
{
    guarded<int>(0, [&] {
        load->load.apply(tree->tree);
        return 0;
    });
}

const char *ce_remote_load_detail(const CERemoteLoad *load)
{
    return load->load.status().detail.c_str();
}

void ce_remote_load_free(CERemoteLoad *load)
{
    delete load;
}

CERemoteFile *ce_remote_file_new(CERemoteTree *tree, const char *path, const char *local)
{
    return guarded<CERemoteFile *>(nullptr, [&] {
        return new CERemoteFile{remote::OpenFile(tree->tree.browser(), path, local), {}};
    });
}

void ce_remote_file_free(CERemoteFile *file)
{
    delete file;
}

void ce_remote_file_attach(CERemoteFile *file, CERemoteTree *tree)
{
    file->file.attach(tree->tree.browser());
}

namespace {

int fileResult(CERemoteFile *file, const remote::Status &status)
{
    file->detail = status.detail;
    return static_cast<int>(status.error);
}

}

int ce_remote_file_fetch(CERemoteFile *file)
{
    return guarded<int>(CE_REMOTE_FAILED, [&] { return fileResult(file, file->file.fetch()); });
}

int ce_remote_file_snapshot(CERemoteFile *file)
{
    return guarded<int>(CE_REMOTE_FAILED, [&] { return fileResult(file, file->file.snapshot()); });
}

int ce_remote_file_publish(CERemoteFile *file, int overwrite, int *state)
{
    return guarded<int>(CE_REMOTE_FAILED, [&] {
        remote::FileState found = remote::FileState::Unchanged;
        const remote::Status status = file->file.publish(overwrite != 0, found);
        *state = static_cast<int>(found);
        return fileResult(file, status);
    });
}

const char *ce_remote_file_detail(const CERemoteFile *file)
{
    return file->detail.c_str();
}

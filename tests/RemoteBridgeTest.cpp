#include "editor_remote_c_api.h"

#include <gtest/gtest.h>

#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

namespace fs = std::filesystem;

std::string read(const fs::path &path)
{
    std::ifstream input(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), {});
}

void write(const fs::path &path, const std::string &text)
{
    std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
}

struct LocalFolder {
    fs::path path = fs::temp_directory_path() / ("ce-puente-" + std::to_string(::getpid()));
    LocalFolder() { fs::create_directories(path); }
    ~LocalFolder()
    {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    std::string at(const char *name) const { return (path / name).string(); }
};

int run(CERemoteTree *tree, int kind, const std::string &path, const std::string &target = {})
{
    CERemoteOperation *operation = ce_remote_operation_new(tree, kind, path.c_str(), target.c_str());
    const int result = ce_remote_operation_run(operation);
    ce_remote_operation_free(operation);
    return result;
}

CEServerProfile profile(int protocol, int port)
{
    return {"", "Ensayo", protocol, "127.0.0.1", port, "prueba", "", "", 1, 1};
}

}

TEST(RemoteBridge, KeepsProfilesAndTheirPasswords)
{
    const LocalFolder local;
    CEServers *servers = ce_servers_open(local.at("perfiles").c_str(), local.at("claves").c_str());
    ASSERT_NE(servers, nullptr);
    CEServerProfile wanted = profile(CE_FTP, 0);
    EXPECT_EQ(ce_server_problem(&wanted), CE_PROFILE_OK);
    wanted.host = "";
    EXPECT_EQ(ce_server_problem(&wanted), CE_PROFILE_HOST);
    wanted.host = "127.0.0.1";

    char id[64] = {};
    ASSERT_EQ(ce_servers_save(servers, &wanted, "secreta", id, sizeof id), CE_SAVE_OK);
    ASSERT_STRNE(id, "");
    ce_servers_free(servers);
    EXPECT_EQ(read(local.path / "claves").find("secreta"), std::string::npos);

    servers = ce_servers_open(local.at("perfiles").c_str(), local.at("claves").c_str());
    ASSERT_EQ(ce_servers_count(servers), 1);
    CEServerProfile kept{};
    ASSERT_EQ(ce_servers_get(servers, 0, &kept), 1);
    EXPECT_STREQ(kept.id, id);
    EXPECT_STREQ(kept.host, "127.0.0.1");
    EXPECT_EQ(ce_servers_get(servers, 1, &kept), 0);
    EXPECT_STREQ(ce_servers_password(servers, id), "secreta");
    EXPECT_EQ(ce_servers_remove(servers, id), 1);
    EXPECT_EQ(ce_servers_count(servers), 0);
    EXPECT_EQ(ce_servers_password(servers, id), nullptr);
    ce_servers_free(servers);
}

/// Contra los servidores desechables de `remote_server.py`. FTPS no entra: esta API usa los certificados
/// del sistema.
class RemoteBridgeServer : public testing::TestWithParam<int> {};

TEST_P(RemoteBridgeServer, EditsAndTransfersWithoutOverwriting)
{
    const char *port = std::getenv(GetParam() == CE_SFTP ? "EDITOR_TEST_SFTP" : "EDITOR_TEST_FTP");
    if (!port)
        GTEST_SKIP() << "sin servidor de ensayo";
    const LocalFolder local;
    CEServerProfile wanted = profile(GetParam(), std::atoi(port));
    CEServerTest *test = ce_server_test_new(&wanted, "clave");
    std::string fingerprint;
    if (GetParam() == CE_SFTP) {
        ASSERT_EQ(ce_server_test_run(test), CE_REMOTE_UNKNOWN_HOST);
        fingerprint = ce_server_test_fingerprint(test);
        ce_server_test_free(test);
        wanted.fingerprint = fingerprint.c_str();
        test = ce_server_test_new(&wanted, "clave");
    }
    ASSERT_EQ(ce_server_test_run(test), CE_REMOTE_OK) << ce_server_test_detail(test);
    CERemoteTree *tree = ce_remote_tree_new(test);
    ce_server_test_free(test);
    ASSERT_NE(tree, nullptr);

    std::string root = ce_remote_tree_root(tree);
    if (root.back() != '/')
        root += '/';
    const std::string folder = root + "ce-puente-" + std::to_string(::getpid());
    const std::string price = folder + "/precio.txt";
    ASSERT_EQ(run(tree, CE_OPERATION_NEW_FOLDER, folder), CE_REMOTE_OK);
    ASSERT_EQ(run(tree, CE_OPERATION_NEW_FILE, price), CE_REMOTE_OK);
    EXPECT_EQ(run(tree, CE_OPERATION_NEW_FILE, price), CE_REMOTE_EXISTS);

    // Editar y publicar; un cambio ajeno detiene la siguiente publicación.
    CERemoteFile *file = ce_remote_file_new(tree, price.c_str(), local.at("abierto").c_str());
    ASSERT_EQ(ce_remote_file_fetch(file), CE_REMOTE_OK) << ce_remote_file_detail(file);
    write(local.path / "abierto", "diez");
    ASSERT_EQ(ce_remote_file_snapshot(file), CE_REMOTE_OK);
    int state = -1;
    ASSERT_EQ(ce_remote_file_publish(file, 0, &state), CE_REMOTE_OK) << ce_remote_file_detail(file);
    EXPECT_EQ(state, CE_FILE_UNCHANGED);

    // Otra transferencia cambia el archivo, con distinto tamaño.
    write(local.path / "ajeno", "cambiado por otra persona");
    CERemoteTransfer *upload = ce_remote_transfer_new(tree, 1);
    ce_remote_transfer_add(upload, local.at("ajeno").c_str(), price.c_str());
    ASSERT_EQ(ce_remote_transfer_scan(upload), CE_REMOTE_OK) << ce_remote_transfer_detail(upload);
    ce_remote_transfer_apply(upload);
    CEFileInfo source{}, destination{};
    ASSERT_EQ(ce_remote_transfer_check(upload, &source, &destination), CE_REMOTE_OK);
    EXPECT_TRUE(source.exists);
    EXPECT_TRUE(destination.exists);
    EXPECT_EQ(destination.size, 4u);
    ASSERT_EQ(ce_remote_transfer_copy(upload), CE_REMOTE_OK) << ce_remote_transfer_detail(upload);
    ce_remote_transfer_next(upload, 0);
    EXPECT_EQ(ce_remote_transfer_has_more(upload), 0);
    EXPECT_EQ(ce_remote_transfer_local(upload), nullptr);
    EXPECT_EQ(ce_remote_transfer_missing_count(upload), 0);
    ce_remote_transfer_free(upload);

    write(local.path / "abierto", "once");
    ASSERT_EQ(ce_remote_file_snapshot(file), CE_REMOTE_OK);
    ASSERT_EQ(ce_remote_file_publish(file, 0, &state), CE_REMOTE_OK);
    EXPECT_EQ(state, CE_FILE_CHANGED);
    ASSERT_EQ(ce_remote_file_publish(file, 1, &state), CE_REMOTE_OK) << ce_remote_file_detail(file);
    EXPECT_EQ(state, CE_FILE_UNCHANGED);
    ce_remote_file_free(file);

    // El árbol lee la carpeta nueva y muestra lo que hay.
    CERemoteTree *branch = ce_remote_tree_branch(tree, folder.c_str());
    CERemoteLoad *load = ce_remote_load_new(branch, folder.c_str());
    ASSERT_EQ(ce_remote_load_run(load), CE_REMOTE_OK) << ce_remote_load_detail(load);
    ce_remote_load_apply(load, branch);
    ce_remote_load_free(load);
    ASSERT_EQ(ce_remote_tree_count(branch), 2);
    CERemoteRow row{};
    ASSERT_EQ(ce_remote_tree_get(branch, 1, &row), 1);
    EXPECT_STREQ(row.name, "precio.txt");
    EXPECT_EQ(row.kind, CE_ROW_FILE);
    ce_remote_tree_free(branch);

    CERemoteTransfer *download = ce_remote_transfer_new(tree, 0);
    ce_remote_transfer_add(download, local.at("bajado").c_str(), price.c_str());
    ASSERT_EQ(ce_remote_transfer_scan(download), CE_REMOTE_OK);
    ce_remote_transfer_apply(download);
    ASSERT_EQ(ce_remote_transfer_check(download, &source, &destination), CE_REMOTE_OK);
    EXPECT_FALSE(destination.exists);
    ASSERT_EQ(ce_remote_transfer_copy(download), CE_REMOTE_OK) << ce_remote_transfer_detail(download);
    ce_remote_transfer_free(download);
    EXPECT_EQ(read(local.path / "bajado"), "once");

    EXPECT_EQ(run(tree, CE_OPERATION_DUPLICATE, price, price), CE_REMOTE_EXISTS);
    // Las carpetas no se eliminan: la de ensayo se va con el servidor desechable.
    EXPECT_NE(run(tree, CE_OPERATION_DELETE, folder), CE_REMOTE_OK);
    EXPECT_EQ(run(tree, CE_OPERATION_DELETE, price), CE_REMOTE_OK);
    ce_remote_tree_free(tree);
}

INSTANTIATE_TEST_SUITE_P(Protocols, RemoteBridgeServer, testing::Values(CE_SFTP, CE_FTP),
                         [](const auto &info) { return info.param == CE_SFTP ? "SFTP" : "FTP"; });

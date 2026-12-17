#pragma once

#include "base/thread_pool.h"
#include "editor/Workspace.hpp"
#include "ui/view.h"

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <string>

namespace cutefish::ui {
class Button;
class ListView;
class Menu;
}

/// Árbol de carpetas de una ventana. Lee cada carpeta en segundo plano.
class ProjectSidebar final : public cutefish::ui::View {
public:
    explicit ProjectSidebar(editor::Workspace &workspace);
    ~ProjectSidebar() override;

    void activate(editor::NodeId id);
    void refreshRows();
    void addRoot(const std::string &path);
    void refreshFolder(editor::NodeId id);
    void removeRoot(editor::NodeId id);

    std::function<void()> onAddFolder;
    std::function<void(const std::string &path)> onOpenFile;
    std::function<void(const std::string &message)> onError;

protected:
    void layout() override;
    void paint(cutefish::ui::Painter &painter) override;

private:
    class Row;
    struct Load {
        cutefish::base::Job job;
        std::shared_ptr<std::atomic_bool> cancel;
    };

    const editor::TreeRow *row(editor::NodeId id) const;
    void expand(editor::NodeId id);
    /// Abandona las lecturas que ya no tienen dónde entregarse.
    void cancelLoad(editor::NodeId id);
    void showMenu(editor::NodeId id, cutefish::ui::View &source, cutefish::ui::PointF position);

    editor::Workspace &m_workspace;
    cutefish::ui::Button *m_add;
    cutefish::ui::ListView *m_list;
    std::map<editor::NodeId, Load> m_loads;
    std::unique_ptr<cutefish::ui::Menu> m_menu;
};

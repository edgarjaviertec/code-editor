#pragma once

#include "editor/Remote.hpp"

namespace editor::remote {

std::unique_ptr<Session> makeFtpSession(Server server);
std::unique_ptr<Session> makeSftpSession(Server server);

/// Una línea de MLSD. Vacío si no es un elemento de la carpeta o no se entiende.
std::optional<Entry> parseMlsd(std::string_view line);
/// Una línea de LIST al estilo Unix. No trae una fecha fiable.
std::optional<Entry> parseList(std::string_view line);

}

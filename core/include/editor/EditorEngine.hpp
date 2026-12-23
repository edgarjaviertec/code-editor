#pragma once

#include "editor/FileIO.hpp"
#include "editor/FileSearch.hpp"
#include "editor/Searcher.hpp"
#include "editor/TabModel.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace editor {

class Document;

/// Todo lo que un trabajador necesita para leer o escribir: no toca el motor.
struct FileRequest {
    enum class Kind { Open, Save };
    Kind kind = Kind::Open;
    DocumentId id = 0;
    /// El texto a escribir; al abrir solo cuenta su ruta.
    FileData data{{}, {}, false, LineEnding::Lf};
    /// Al abrir, la codificación a usar; vacía la deduce de los bytes.
    std::string encoding;
    std::optional<FileStamp> expected;
    bool overwrite = false;
    std::uint64_t checkpoint = 0;
    /// Fallo detectado al preparar; el trabajo no hace nada.
    std::error_code error;
};

struct FileResult {
    FileRequest request;
    FileData data{{}, {}, false, LineEnding::Lf};
    std::optional<FileStamp> stamp;
    std::error_code error;
};

/// Un conteo para hacer fuera del hilo del motor: lleva todo lo que necesita.
struct CountRequest {
    DocumentId id = 0;
    std::uint64_t revision = 0;
    /// Distingue dos peticiones sobre el mismo texto.
    std::uint64_t number = 0;
    std::string pattern;
    Searcher::Options options;
    std::optional<TextRange> scope;
    /// Copia del texto que ya no cambia; nula si el documento no existe.
    std::shared_ptr<const TextBuffer> text;
    /// Ponerlo a true, desde cualquier hilo, abandona el conteo.
    std::shared_ptr<std::atomic_bool> cancelled;
    /// La selección principal al pedir el conteo, ordenada.
    std::optional<TextRange> current;
};

struct CountResult {
    enum class Status { Done, InvalidPattern, Cancelled, LimitExceeded, Failed };
    DocumentId id = 0;
    std::uint64_t revision = 0;
    std::uint64_t number = 0;
    Status status = Status::Failed;
    /// Solo vale con «Done».
    std::size_t count = 0;
    /// El lugar de la selección entre las coincidencias, desde 1; 0 si no es una de ellas.
    std::size_t position = 0;
};

class EditorEngine {
public:
    EditorEngine();
    ~EditorEngine();

    /// Devuelve 0, que nunca identifica un documento, si el texto no es UTF-8 válido.
    DocumentId newDocument(std::string_view initial);
    /// nullptr si no existe. El puntero vale mientras viva el documento.
    Document *document(DocumentId id);
    const Document *document(DocumentId id) const;
    /// El documento que ya tiene ese archivo, aunque se llegue por otra ruta.
    std::optional<DocumentId> findOpen(const fs::path &path) const;
    /// Devuelve el ya abierto si lo hay; 0 y «ec» si no se puede leer.
    DocumentId openFile(const fs::path &path, std::error_code &ec);
    /// Vuelve a leer el archivo del documento con otra codificación, sin tocar el hilo de la E/S: el documento
    /// debe tener ruta y no tener cambios sin guardar. Reinicia el texto, las selecciones y el historial.
    bool reopen(DocumentId id, std::string_view encoding, std::error_code &ec);
    /// Descarta los cambios sin guardar y vuelve a leer el archivo con la codificación que ya tenía. Reinicia el
    /// texto, las selecciones y el historial. Para cuando el archivo cambió en el disco y se prefiere esa versión.
    bool reload(DocumentId id, std::error_code &ec);
    /// Sin «overwrite» no pisa un archivo ajeno ni uno cambiado desde que se leyó.
    bool saveAs(DocumentId id, const fs::path &path, std::error_code &ec, bool overwrite = false);
    TabModel &tabs() { return m_tabs; }
    const TabModel &tabs() const { return m_tabs; }
    /// Las tres fases de la E/S: preparar y terminar en el hilo del motor,
    /// perform() en cualquiera. Todo lo preparado debe terminarse o descartarse.
    FileRequest prepareOpen(const fs::path &path);
    FileRequest prepareSave(DocumentId id, const fs::path &path, bool overwrite = false);
    static FileResult perform(const FileRequest &request);
    /// El documento abierto o guardado; 0 y «ec» si falló.
    DocumentId finish(FileResult result, std::error_code &ec);
    /// Conteo en tres fases, como la E/S. Preparar cancela el conteo anterior del mismo documento.
    CountRequest prepareCount(DocumentId id, std::string_view pattern, Searcher::Options options,
                              std::optional<TextRange> scope);
    /// En cualquier hilo.
    static CountResult perform(const CountRequest &request);
    /// false si el resultado ya no sirve: hay otra petición, el texto cambió o el documento se cerró.
    bool accepts(const CountResult &result) const;
    /// Copias de los documentos con ruta y cambios sin guardar, para buscar en ellas desde otro hilo.
    std::vector<UnsavedText> unsavedTexts() const;
    /// Devuelve false si no existe, o si tiene cambios y no se pide descartarlos.
    bool close(DocumentId id, bool discard);
    bool contains(DocumentId id, int line) const;
    /// Requiere contains(). La vista vence al modificar o destruir el documento.
    std::string_view line(DocumentId id, int line) const;

private:
    bool reread(DocumentId id, std::string_view encoding, bool discardChanges, std::error_code &ec);
    std::unordered_map<DocumentId, std::unique_ptr<Document>> m_documents;
    DocumentId m_lastId = 0;
    struct Counting {
        std::uint64_t number = 0;
        std::uint64_t revision = 0;
        /// Se reutiliza mientras algún trabajo la conserve; sin trabajos no ocupa memoria.
        std::weak_ptr<const TextBuffer> text;
        std::shared_ptr<std::atomic_bool> cancelled;
    };
    std::unordered_map<DocumentId, Counting> m_counts;
    std::uint64_t m_lastCount = 0;
    TabModel m_tabs;
};

}

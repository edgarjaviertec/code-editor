// Mediciones de rendimiento del motor, con la tabla de escenarios de la fase 19.
//
//   performance_test [--quick] [--out archivo.md]
//
// Imprime tablas en Markdown. Los umbrales son objetivos para decidir dónde optimizar, no criterios
// de aprobación: el programa termina con 0 aunque no se alcancen. Solo vale una compilación Release;
// con una de depuración lo avisa. «--quick» usa tamaños pequeños y lo ejecuta CTest como humo.
//
// Qué NO mide: el dibujo ni la presentación (Core Text, Skia, el compositor). Eso depende del
// cliente y se observa aparte; aquí se mide el trabajo del motor que precede a cada cuadro.
#include "editor/Document.hpp"
#include "editor/EditorEngine.hpp"
#include "editor/FileIndex.hpp"
#include "editor/Searcher.hpp"
#include "editor/Syntax.hpp"
#include "editor/Unicode.hpp"
#include "editor/Version.hpp"
#ifdef EDITOR_HAVE_C_API
#include "editor_c_api.h"
#endif

#include <sys/resource.h>
#include <sys/utsname.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach/mach.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <numeric>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

struct Timings {
    double medianMs;
    double p95Ms;
    double maximumMs;
};

double elapsedMs(Clock::time_point since)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - since).count();
}

Timings summarize(std::vector<double> samples)
{
    if (samples.empty())
        return {0, 0, 0};
    std::sort(samples.begin(), samples.end());
    const auto at = [&](double fraction) {
        return samples[std::min(samples.size() - 1, static_cast<std::size_t>(fraction * samples.size()))];
    };
    return {at(0.5), at(0.95), samples.back()};
}

/// Mide la ejecución completa de «run»: «warmup» veces sin contar y «repetitions» contadas.
Timings measure(int warmup, int repetitions, const std::function<void()> &run)
{
    for (int i = 0; i < warmup; ++i)
        run();
    std::vector<double> samples;
    for (int i = 0; i < repetitions; ++i) {
        const auto start = Clock::now();
        run();
        samples.push_back(elapsedMs(start));
    }
    return summarize(std::move(samples));
}

/// Como measure, pero «run» devuelve su propia medida: sirve cuando hay que preparar o deshacer
/// algo que no cuenta (insertar y deshacer, midiendo solo la inserción).
Timings measureEach(int warmup, int repetitions, const std::function<double()> &run)
{
    for (int i = 0; i < warmup; ++i)
        run();
    std::vector<double> samples;
    for (int i = 0; i < repetitions; ++i)
        samples.push_back(run());
    return summarize(std::move(samples));
}

/// Texto de código con «lines» líneas y, en cada una, «matchesPerLine» veces la palabra «needle».
std::string makeText(int lines, int matchesPerLine)
{
    std::string text;
    text.reserve(static_cast<std::size_t>(lines) * (32 + matchesPerLine * 7));
    for (int i = 0; i < lines; ++i) {
        text += "int value_" + std::to_string(i) + " = " + std::to_string(i % 97) + "; //";
        for (int k = 0; k < matchesPerLine; ++k)
            text += " needle";
        text += '\n';
    }
    return text;
}

double residentMiB()
{
#ifdef __APPLE__
    mach_task_basic_info info;
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &count)
        == KERN_SUCCESS)
        return static_cast<double>(info.resident_size) / (1024.0 * 1024.0);
    return 0;
#else
    std::ifstream statm("/proc/self/statm");
    long total = 0, resident = 0;
    statm >> total >> resident;
    return static_cast<double>(resident) * static_cast<double>(sysconf(_SC_PAGESIZE)) / (1024.0 * 1024.0);
#endif
}

struct Report {
    std::FILE *out;
    void heading(const char *title, const char *goal)
    {
        std::fprintf(out, "\n### %s\n\n%s\n\n| Operación | Muestras | Mediana ms | p95 ms | Máximo ms | Nota |\n| --- | ---: | ---: | ---: | ---: | --- |\n",
                     title, goal);
    }
    void row(const std::string &operation, int samples, const Timings &t, const std::string &note = {})
    {
        std::fprintf(out, "| %s | %d | %.3f | %.3f | %.3f | %s |\n", operation.c_str(), samples, t.medianMs, t.p95Ms,
                     t.maximumMs, note.c_str());
        std::fflush(out);
    }
};

struct Sizes {
    int bigLines, cursors, insertions, longLine, files, searchLines, pathologicalLines;
    int warmup, repetitions;
    int emmetSmall, emmetBig, emmetCursors;
    int costlyLines;
};

editor::Selections caretsEvery(int lines, int count, int column)
{
    editor::Selections result{{}, 0};
    for (int k = 0; k < count; ++k) {
        const int line = static_cast<int>(static_cast<long long>(k) * lines / count);
        result.items.push_back({{line, column}, {line, column}});
    }
    return result;
}

volatile std::size_t sink = 0; // Impide que el compilador elimine el trabajo medido.

/// Un escenario que no hace lo esperado daría tiempos sin sentido: se detiene el programa.
void require(bool condition, const char *what)
{
    if (condition)
        return;
    std::fprintf(stderr, "performance_test: falló la comprobación: %s\n", what);
    std::exit(1);
}

// 1. Muchas líneas y muchos cursores. Lo que precede a un cuadro: líneas visibles con su
//    resaltado y las selecciones; y lo que cuesta editar con todos los cursores a la vez.
void manyLinesManyCursors(Report &report, const Sizes &sizes)
{
    editor::EditorEngine engine;
    const std::string text = makeText(sizes.bigLines, 0);
    const auto loadStart = Clock::now();
    const editor::DocumentId id = engine.newDocument(text);
    editor::Document &document = *engine.document(id);
    document.setLanguage("cpp");
    const double loadMs = elapsedMs(loadStart);
    const auto carets = caretsEvery(sizes.bigLines, sizes.cursors, 4);

    char goal[256];
    std::snprintf(goal, sizeof goal,
                  "%d líneas (%.1f MiB) y %d cursores. Objetivo: p95 ≤ 16,7 ms de preparación de un cuadro (60 Hz). "
                  "Carga y resaltado inicial: %.1f ms.",
                  sizes.bigLines, static_cast<double>(text.size()) / (1024.0 * 1024.0), sizes.cursors, loadMs);
    report.heading("100 000 líneas y 1 000 cursores", goal);

    report.row("colocar los cursores", sizes.repetitions, measureEach(sizes.warmup, sizes.repetitions, [&] {
        const auto start = Clock::now();
        document.setSelections(carets);
        return elapsedMs(start);
    }));
    document.setSelections(carets);

    report.row("escribir un carácter en todos los cursores", sizes.repetitions,
               measureEach(sizes.warmup, sizes.repetitions, [&] {
                   const auto start = Clock::now();
                   document.insertText("x");
                   const double ms = elapsedMs(start);
                   document.undo();
                   return ms;
               }));
    report.row("deshacer esa escritura", sizes.repetitions, measureEach(sizes.warmup, sizes.repetitions, [&] {
        document.insertText("x");
        const auto start = Clock::now();
        document.undo();
        return elapsedMs(start);
    }));

    // Cuadro: 60 líneas visibles, su resaltado y las selecciones que caen en ellas (una pasada).
    const auto frame = [&](int first) {
        std::size_t cursorsInView = 0;
        for (int line = first; line < first + 60; ++line) {
            sink = sink + document.buffer().line(line).size() + document.syntaxSpans(line).size();
        }
        for (const auto &item : document.selections().items)
            cursorsInView += item.cursor.line >= first && item.cursor.line < first + 60;
        sink = sink + cursorsInView;
    };
    const int cold = sizes.bigLines - 100;
    report.row("cuadro con caché fría (una muestra, lejos de lo ya resaltado)", 1,
               measure(0, 1, [&] { frame(cold); }));
    report.row("el mismo tramo por segunda vez", 1, measure(0, 1, [&] { frame(cold); }));
    report.row("cuadro con caché caliente", sizes.repetitions,
               measure(sizes.warmup, sizes.repetitions, [&] { frame(sizes.bigLines / 2); }),
               "resaltado + línea + una pasada por los cursores; sin dibujar");
}

// 2. Muchas inserciones en una línea y muchos saltos de línea, cada una medida por separado.
void manyInsertionsAndBreaks(Report &report, const Sizes &sizes)
{
    report.heading("1 000 inserciones en una línea y 1 000 saltos",
                   "Cada operación se mide por separado (p95 de las operaciones sueltas). "
                   "El vector de líneas desplaza todas las siguientes al insertar un salto.");
    for (const bool breaks : {false, true}) {
        editor::EditorEngine engine;
        const int lines = sizes.bigLines;
        editor::Document &document = *engine.document(engine.newDocument(makeText(lines, 0)));
        document.setLanguage("cpp");
        document.setSelections(editor::Selections{{{{lines / 2, 4}, {lines / 2, 4}}}, 0});
        const double before = residentMiB();
        std::vector<double> samples;
        for (int i = 0; i < sizes.insertions; ++i) {
            const auto start = Clock::now();
            breaks ? document.insertNewline(false) : document.insertText("a");
            samples.push_back(elapsedMs(start));
        }
        char note[96];
        std::snprintf(note, sizeof note, "memoria %.1f → %.1f MiB", before, residentMiB());
        report.row(breaks ? "insertar un salto de línea en medio del texto" : "insertar un carácter en la misma línea",
                   sizes.insertions, summarize(samples), note);
        // Todo el lote es un solo grupo de deshacer si se fusionó, o varios: lo que importa es el coste.
        const auto start = Clock::now();
        require(document.undo(), "hay algo que deshacer");
        const double firstMs = elapsedMs(start);
        int calls = 1;
        while (document.undo())
            ++calls;
        const double totalMs = elapsedMs(start);
        report.row(breaks ? "deshacer un salto (primera llamada)" : "deshacer una inserción (primera llamada)", 1,
                   summarize({firstMs}));
        std::snprintf(note, sizeof note, "%d llamadas que modifican el documento", calls);
        report.row(breaks ? "deshacer todos los saltos" : "deshacer todas las inserciones", 1, summarize({totalMs}),
                   note);
    }
}

// 3. Una sola línea de 200 000 bytes con acentos y emojis.
void oneHugeLine(Report &report, const Sizes &sizes)
{
    std::string line = "const s = '";
    while (static_cast<int>(line.size()) < sizes.longLine) {
        line += "ñandú😀 abc needle ";
    }
    line += "';";
    editor::EditorEngine engine;
    editor::Document &document = *engine.document(engine.newDocument(line));
    document.setLanguage("js");
    char goal[160];
    std::snprintf(goal, sizeof goal, "Una línea de %zu bytes (%zu unidades UTF-16). Con resaltado, el motor la acota a %zu unidades.",
                  line.size(), editor::Unicode::utf16Length(line), editor::Syntax::maxLineUnits);
    report.heading("Una línea de 200 000 bytes", goal);

    report.row("resaltado de la línea", sizes.repetitions, measure(sizes.warmup, sizes.repetitions, [&] {
        sink = sink + document.syntaxSpans(0).size();
    }), "con caché");
    report.row("longitud UTF-16 y conversión de posición", sizes.repetitions,
               measure(sizes.warmup, sizes.repetitions, [&] {
                   const std::string &text = document.buffer().line(0);
                   sink = sink + editor::Unicode::byteFromUtf16(text, editor::Unicode::utf16Length(text) / 2);
               }));
    const int middle = static_cast<int>(line.size() / 2);
    document.setSelections(editor::Selections{{{{0, middle}, {0, middle}}}, 0});
    report.row("insertar en medio", sizes.repetitions, measureEach(sizes.warmup, sizes.repetitions, [&] {
        const auto start = Clock::now();
        document.insertText("x");
        const double ms = elapsedMs(start);
        document.undo();
        return ms;
    }));
    const editor::Searcher needle("needle", {});
    report.row("contar coincidencias", sizes.repetitions, measure(sizes.warmup, sizes.repetitions, [&] {
        sink = sink + document.countMatches(needle, std::nullopt);
    }));
    report.row("seleccionar todas las coincidencias", sizes.repetitions / 5 + 1,
               measure(2, sizes.repetitions / 5 + 1, [&] { sink = sink + document.selectAllMatches(needle, std::nullopt); }));
}

/// Documento preparado para expandir: cada cursor está al final de su abreviatura.
struct EmmetCase {
    std::string text;
    editor::Selections carets{{}, 0};
    std::vector<std::string> expected; ///< Contenido de cada línea con cursor; vacío si no debe expandir.
};

/// «lines» líneas de relleno con «cursors» líneas de abreviatura repartidas; la última cierra un tramo.
EmmetCase emmetLines(int lines, int cursors, const std::string &filler, const std::string &abbreviation,
                     const std::string &expected, const std::string &head = {})
{
    EmmetCase result;
    result.text = head;
    const int offset = static_cast<int>(std::count(head.begin(), head.end(), '\n'));
    const int step = lines / cursors;
    for (int i = 0; i < lines; ++i) {
        if (i % step == step - 1) {
            const editor::TextPosition caret{offset + i, static_cast<int>(abbreviation.size())};
            result.carets.items.push_back({caret, caret});
            result.expected.push_back(expected);
            result.text += abbreviation + "\n";
        } else {
            result.text += filler + "\n";
        }
    }
    return result;
}

/// Plantilla con bloques reales de PHP, estilo y script; los cursores alternan entre HTML y CSS.
EmmetCase emmetTemplate(int lines, int cursors)
{
    EmmetCase result;
    const std::vector<std::string> block = {"<?php if ($visible): ?>", "<p class=\"tarjeta\">Información</p>",
                                            "<?= $titulo ?>",          "<style>",
                                            ".cta { color: red; }",    "</style>",
                                            "<script>",                "const a = 1;",
                                            "</script>",               "<?php endif; ?>"};
    const int blocks = lines / static_cast<int>(block.size());
    const int step = std::max(1, blocks / cursors);
    int line = 0, placed = 0;
    for (int b = 0; b < blocks; ++b) {
        const bool here = b % step == step - 1 && placed < cursors;
        const bool css = placed % 2 == 1;
        for (std::size_t i = 0; i < block.size(); ++i) {
            std::string content = block[i];
            if (here && i == (css ? 4u : 1u)) {
                content = css ? "m10" : "div.cta";
                const editor::TextPosition caret{line, static_cast<int>(content.size())};
                result.carets.items.push_back({caret, caret});
                result.expected.push_back(css ? "margin: 10px;" : "<div class=\"cta\"></div>");
                ++placed;
            }
            result.text += content + "\n";
            ++line;
        }
    }
    return result;
}

void measureExpansion(Report &report, const Sizes &sizes, const std::string &name, const std::string &language,
                      const EmmetCase &scenario)
{
    editor::Document document(scenario.text);
    document.setLanguage(language);
    const bool expands = !scenario.expected.empty() && !scenario.expected.front().empty();
    report.row(name, sizes.repetitions, measureEach(sizes.warmup, sizes.repetitions, [&] {
        document.setSelections(scenario.carets);
        const auto start = Clock::now();
        const bool expanded = document.expandAbbreviation(language, "  ");
        const double ms = elapsedMs(start);
        require(expanded == expands, "resultado de la expansión");
        require(document.selections().items.size() == scenario.carets.items.size(), "número de selecciones");
        if (expanded) {
            for (std::size_t i = 0; i < scenario.expected.size(); ++i)
                require(document.buffer().line(document.selections().items[i].cursor.line) == scenario.expected[i],
                        "contenido expandido");
            require(document.undo(), "deshacer la expansión");
        }
        require(!document.modified() && document.selections() == scenario.carets, "estado restaurado");
        return ms;
    }));
}

// 4. Tab: lo que tarda Emmet según el tamaño del archivo y el número de cursores.
void emmetExpansion(Report &report, const Sizes &sizes)
{
    report.heading("Expansión de Emmet (Tab)", "Solo «expandAbbreviation»; el documento se prepara y se restaura fuera "
                                               "del cronómetro.");
    const std::string paragraph = "<p class=\"tarjeta\">Información</p>";
    const std::string div = "<div class=\"cta\"></div>";
    const std::pair<int, int> shapes[] = {
        {sizes.emmetSmall, 1}, {sizes.emmetBig, 1}, {sizes.emmetBig, sizes.emmetCursors}};
    for (const auto &[lines, cursors] : shapes) {
        const std::string size = std::to_string(lines) + " líneas, " + std::to_string(cursors) + " cursores";
        measureExpansion(report, sizes, "HTML `div.cta`, " + size, "html",
                         emmetLines(lines, cursors, paragraph, "div.cta", div));
        measureExpansion(report, sizes, "HTML en PHP `div.cta`, " + size, "php",
                         emmetLines(lines, cursors, paragraph, "div.cta", div, "<?php $a = 1; ?>\n"));
        measureExpansion(report, sizes, "CSS `m10`, " + size, "css",
                         emmetLines(lines, cursors, ".cta { color: red; }", "m10", "margin: 10px;"));
        measureExpansion(report, sizes, "HTML sin abreviatura (4 espacios), " + size, "html",
                         emmetLines(lines, cursors, paragraph, "    ", ""));
    }
    EmmetCase wide;
    for (int k = 0; k < sizes.emmetCursors; ++k) {
        wide.text += "div.cta";
        const editor::TextPosition caret{0, static_cast<int>(wide.text.size())};
        wide.carets.items.push_back({caret, caret});
        wide.text += " ";
    }
    std::string joined;
    for (int k = 0; k < sizes.emmetCursors; ++k)
        joined += div + " ";
    wide.expected.assign(wide.carets.items.size(), joined);
    measureExpansion(report, sizes, "HTML, varios cursores en una línea", "html", wide);
    measureExpansion(report, sizes, "plantilla PHP mixta, varios cursores", "php",
                     emmetTemplate(sizes.emmetBig, sizes.emmetCursors));
    // Un selector CSS de 20 001 caracteres cuyo final («d») sí se expande en CSS, pero que en HTML obliga a
    // analizar toda la cadena `a>a>…`. El resultado esperado se toma de una primera expansión.
    std::string selector;
    for (int k = 0; k < 10000; ++k)
        selector += "a>";
    selector += "d";
    EmmetCase longSelector;
    longSelector.text = selector;
    const editor::TextPosition end{0, static_cast<int>(selector.size())};
    longSelector.carets.items.push_back({end, end});
    {
        editor::Document probe(selector);
        probe.setLanguage("css");
        probe.setSelections(longSelector.carets);
        require(probe.expandAbbreviation("css", "  "), "el selector largo se expande en CSS");
        longSelector.expected.push_back(probe.buffer().line(probe.selections().items[0].cursor.line));
    }
    measureExpansion(report, sizes, "CSS, selector de 20 001 caracteres", "css", longSelector);
}

// 5. Cincuenta mil rutas de dos proyectos.
void pathIndex(Report &report, const Sizes &sizes)
{
    const fs::path base = fs::canonical(fs::temp_directory_path()) / ("performance-" + std::to_string(::getpid()));
    fs::remove_all(base);
    // Mitad de los archivos en cada proyecto, 100 por carpeta, cada carpeta dentro de «moduloN/src».
    std::vector<fs::path> roots;
    for (const char *project : {"proyecto-a", "proyecto-b"}) {
        const fs::path root = base / project;
        roots.push_back(root);
        for (int made = 0, d = 0; made < sizes.files / 2; ++d) {
            const fs::path directory = root / ("modulo" + std::to_string(d)) / "src";
            fs::create_directories(directory);
            for (int f = 0; f < 100 && made < sizes.files / 2; ++f, ++made)
                std::ofstream(directory / ("archivo_" + std::to_string(d) + "_" + std::to_string(f)
                                           + (f % 3 == 0 ? ".cpp" : f % 3 == 1 ? ".h" : ".txt")));
        }
    }
    editor::FileIndex index;
    index.start(roots);
    const std::atomic_bool cancel{false};

    report.heading("50 000 rutas de dos proyectos",
                   "Objetivo: p95 ≤ 100 ms de la tecla a los resultados con el índice caliente. El primer lote en frío se mide aparte.");
    const auto first = Clock::now();
    index.advance(32, cancel);
    report.row("primer lote en frío (32 carpetas)", 1, summarize({elapsedMs(first)}),
               "tras crear los archivos: la caché del sistema está caliente");
    const auto rest = Clock::now();
    while (!index.advance(256, cancel)) {
    }
    char note[96];
    std::snprintf(note, sizeof note, "%zu archivos indexados", index.size());
    report.row("recorrer todo lo demás", 1, summarize({elapsedMs(rest)}), note);

    const std::vector<std::string> queries = {"archivo_7_", "src", "modulo9", ".h", "zzzz", "archivo_42_17.t", ""};
    std::size_t next = 0;
    report.row("buscar (consultas variadas, límite 50)", sizes.repetitions * 3,
               measure(sizes.warmup, sizes.repetitions * 3, [&] {
                   sink = sink + index.top(queries[next++ % queries.size()], 50).size();
               }));
    fs::remove_all(base);
}

// El conteo en segundo plano: lo que cuesta en el hilo del motor, cuánto tarda en abandonarse y su copia.
void backgroundCount(Report &report, const Sizes &sizes)
{
    editor::EditorEngine engine;
    const editor::DocumentId id = engine.newDocument(makeText(sizes.bigLines, 4));
    const std::string goal = std::to_string(sizes.bigLines) + " líneas con 4 coincidencias cada una.";
    report.heading("Conteo en segundo plano", goal.c_str());
    const auto prepare = [&] { return engine.prepareCount(id, "needle", {}, std::nullopt); };

    report.row("preparar copiando el texto", sizes.repetitions, measureEach(sizes.warmup, sizes.repetitions, [&] {
        const auto start = Clock::now();
        const auto request = prepare();
        return elapsedMs(start);
    }));
    // La memoria del proceso no lo refleja (reutiliza huecos ya liberados): se calcula el mínimo que ocupa.
    const auto held = prepare();
    const double copyMiB = static_cast<double>(held.text->byteSize()
                                               + static_cast<std::size_t>(held.text->lineCount()) * sizeof(std::string))
        / (1024.0 * 1024.0);
    char note[96];
    std::snprintf(note, sizeof note, "la copia ocupa al menos %.1f MiB", copyMiB);
    report.row("preparar reutilizando la copia", sizes.repetitions, measure(sizes.warmup, sizes.repetitions, [&] {
        sink = sink + prepare().number;
    }), note);
    report.row("preparar y contar entero", sizes.repetitions / 5 + 1, measure(1, sizes.repetitions / 5 + 1, [&] {
        const auto result = editor::EditorEngine::perform(prepare());
        require(result.status == editor::CountResult::Status::Done
                    && result.count == static_cast<std::size_t>(sizes.bigLines) * 4,
                "conteo completo");
    }));
    // Solo cuentan las cancelaciones que de verdad interrumpieron el trabajo: si el conteo ya había terminado a
    // los 2 ms, medir la cancelación sería medir nada y se anota aparte.
    std::vector<double> interrupted;
    int finishedFirst = 0;
    const int attempts = sizes.repetitions / 5 + 1;
    for (int i = 0; i < attempts + 1; ++i) {
        const auto request = prepare();
        std::atomic_bool started{false};
        editor::CountResult::Status status = editor::CountResult::Status::Failed;
        std::thread worker([&] {
            started = true;
            const auto result = editor::EditorEngine::perform(request);
            status = result.status;
            sink = sink + result.count;
        });
        while (!started) {
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        const auto start = Clock::now();
        request.cancelled->store(true);
        worker.join();
        const double ms = elapsedMs(start);
        if (i == 0)
            continue;  // calentamiento
        if (status == editor::CountResult::Status::Cancelled)
            interrupted.push_back(ms);
        else
            ++finishedFirst;
    }
    char cancelNote[96];
    std::snprintf(cancelNote, sizeof cancelNote, "%d de %d terminaron antes de cancelar y no cuentan", finishedFirst,
                  attempts);
    // El tamaño se toma antes: el orden de evaluación de los argumentos cambia entre compiladores.
    const int interruptedCount = static_cast<int>(interrupted.size());
    report.row("cancelar en marcha y esperar al hilo", interruptedCount,
               summarize(interrupted.empty() ? std::vector<double>{0.0} : std::move(interrupted)), cancelNote);
}

// 6. Búsqueda densa y expresiones costosas, en el hilo que llama.
void denseSearch(Report &report, const Sizes &sizes)
{
    editor::EditorEngine engine;
    const std::string text = makeText(sizes.searchLines, 4);
    editor::Document &document = *engine.document(engine.newDocument(text));
    char goal[160];
    std::snprintf(goal, sizeof goal, "%d líneas con 4 coincidencias cada una (%.1f MiB). Lo que importa es cuánto bloquea el hilo.",
                  sizes.searchLines, static_cast<double>(text.size()) / (1024.0 * 1024.0));
    report.heading("Búsqueda densa y expresiones costosas", goal);

    const auto timeCount = [&](const char *name, const char *pattern, editor::Searcher::Options options) {
        const editor::Searcher search(pattern, options);
        std::size_t matches = 0;
        const Timings t = measure(2, 10, [&] { matches = document.countMatches(search, std::nullopt); });
        report.row(name, 10, t, std::to_string(matches) + " coincidencias");
    };
    timeCount("contar literal", "needle", {});
    timeCount("contar literal con mayúsculas", "needle", {.caseSensitive = true});
    timeCount("contar palabra entera", "needle", {.wholeWords = true});
    timeCount("contar expresión sencilla", "ne+dle", {.regularExpression = true});
    timeCount("contar expresión con alternativas", "(needle|value_\\d+)", {.regularExpression = true});

    timeCount("contar literal sin resultados", "zzzz", {});

    // Cambiar la consulta crea otra; repetir la búsqueda reutiliza la que ya existe.
    const auto timeQuery = [&](const std::string &name, const char *pattern, editor::Searcher::Options options,
                               const editor::Document &target) {
        report.row("crear la consulta " + name, sizes.repetitions, measure(sizes.warmup, sizes.repetitions, [&] {
            const editor::Searcher search(pattern, options);
            sink = sink + search.valid();
        }));
        const editor::Searcher reused(pattern, options);
        report.row("contar en documento pequeño, " + name + " ya creada", sizes.repetitions,
                   measure(sizes.warmup, sizes.repetitions,
                           [&] { sink = sink + target.countMatches(reused, std::nullopt); }));
        report.row("crear y contar en documento pequeño, " + name, sizes.repetitions,
                   measure(sizes.warmup, sizes.repetitions, [&] {
                       const editor::Searcher search(pattern, options);
                       sink = sink + target.countMatches(search, std::nullopt);
                   }));
    };
    const editor::Document small(makeText(50, 4));
    timeQuery("literal", "needle", {}, small);
    timeQuery("regex", "(needle|value_\\d+)", {.regularExpression = true}, small);

    {
        const editor::Searcher search("needle", {});
        report.row("seleccionar todas (una selección por coincidencia)", 5, measure(1, 5, [&] {
            sink = sink + document.selectAllMatches(search, std::nullopt);
        }), "después hay muchísimas selecciones");
    }

    // Expresión catastrófica. El motor no pone límite propio: se detiene cuando PCRE2 agota su límite
    // de coincidencias por omisión y entonces lanza un error en la primera línea que lo supera.
    // Se mide cuánto tarda en volver y si la cancelación sirve de algo dentro de esa línea.
    editor::Document &bad = *engine.document(engine.newDocument([&] {
        std::string lines;
        for (int i = 0; i < sizes.pathologicalLines; ++i)
            lines += std::string(26, 'a') + "b\n";
        return lines;
    }()));
    const auto describe = [](const std::exception &error, bool cancelled) {
        return cancelled ? std::string("cancelada") : std::string("error del motor: ") + error.what();
    };
    {
        std::string outcome = "terminó sin error";
        const auto start = Clock::now();
        try {
            const editor::Searcher search("(a+)+$", {.regularExpression = true});
            bad.countMatches(search, std::nullopt);
        } catch (const editor::SearchCancelled &error) {
            outcome = describe(error, true);
        } catch (const std::exception &error) {
            outcome = describe(error, false);
        }
        report.row("expresión catastrófica `(a+)+$` (línea de 26 «a» y una «b»)", 1, summarize({elapsedMs(start)}),
                   "tiempo hasta volver: " + outcome);
    }
    {
        std::string outcome = "terminó sin error";
        const auto start = Clock::now();
        const editor::Searcher cancellable("(a+)+$", {.regularExpression = true},
                                           [&] { return elapsedMs(start) > 5.0; });
        try {
            bad.countMatches(cancellable, std::nullopt);
        } catch (const editor::SearchCancelled &error) {
            outcome = describe(error, true);
        } catch (const std::exception &error) {
            outcome = describe(error, false);
        }
        report.row("la misma búsqueda con cancelación pedida a los 5 ms", 1, summarize({elapsedMs(start)}),
                   "la señal se comprueba entre líneas, no dentro de una: " + outcome);
    }

    // Líneas costosas que quedan por debajo del límite de PCRE2: el tiempo se acumula línea a línea.
    for (const int letters : {18, 22}) {
        std::string lines;
        for (int i = 0; i < sizes.costlyLines; ++i)
            lines += std::string(static_cast<std::size_t>(letters), 'a') + "b\n";
        const editor::Document costly(lines);
        const editor::Searcher search("(a+)+$", {.regularExpression = true});
        std::string outcome = "terminó sin error";
        const auto start = Clock::now();
        try {
            costly.countMatches(search, std::nullopt);
        } catch (const std::exception &error) {
            outcome = describe(error, false);
        }
        report.row(std::to_string(sizes.costlyLines) + " líneas costosas de " + std::to_string(letters) + " «a»", 1,
                   summarize({elapsedMs(start)}), outcome);
    }
}

#ifdef EDITOR_HAVE_C_API
// 7. Cruce del puente: cuántas llamadas y cuántos bytes por cuadro de 60 líneas.
void bridgeCrossing(Report &report, const Sizes &sizes)
{
    CEEngine *engine = ce_create();
    const std::string text = makeText(sizes.bigLines, 0);
    CEDocument id = 0;
    ce_new_document(engine, {reinterpret_cast<const uint8_t *>(text.data()), text.size()}, &id);
    const std::string language = "cpp";
    ce_set_language(engine, id, {reinterpret_cast<const uint8_t *>(language.data()), language.size()});
    const int first = sizes.bigLines / 2;
    report.heading("Cruce C, Swift y AppKit (llamadas y bytes por cuadro de 60 líneas)",
                   "Solo se mide la API C; la copia a String de Swift y el diseño de glifos dependen del cliente. "
                   "Las líneas se prestan, no se copian: «bytes» es lo que el cliente podría llegar a leer.");
    CESpan spans[256];

    std::size_t bytes = 0, calls = 0;
    const auto perLine = measure(sizes.warmup, sizes.repetitions, [&] {
        bytes = calls = 0;
        for (int line = first; line < first + 60; ++line) {
            CEBytes one;
            ce_line(engine, id, line, &one);
            std::size_t count = 0;
            ce_spans(engine, id, line, spans, 256, &count);
            bytes += one.size;
            calls += 2;
        }
    });
    report.row("línea a línea: ce_line + ce_spans", sizes.repetitions, perLine,
               std::to_string(calls) + " llamadas, " + std::to_string(bytes) + " bytes");

    CEBytes views[60];
    const auto batched = measure(sizes.warmup, sizes.repetitions, [&] {
        bytes = 0;
        calls = 1;
        ce_lines(engine, id, first, 60, views);
        for (int i = 0; i < 60; ++i) {
            std::size_t count = 0;
            ce_spans(engine, id, first + i, spans, 256, &count);
            bytes += views[i].size;
            ++calls;
        }
    });
    report.row("en lote: ce_lines + ce_spans", sizes.repetitions, batched,
               std::to_string(calls) + " llamadas, " + std::to_string(bytes) + " bytes");

    std::vector<CESelection> carets(static_cast<std::size_t>(sizes.cursors));
    for (int k = 0; k < sizes.cursors; ++k) {
        const int line = static_cast<int>(static_cast<long long>(k) * sizes.bigLines / sizes.cursors);
        carets[static_cast<std::size_t>(k)] = {{line, 4}, {line, 4}};
    }
    const int setCode = ce_set_selections(engine, id, carets.data(), carets.size(), 0);
    std::vector<CESelection> out(carets.size());
    std::size_t count = 0, primary = 0;
    int readCode = CE_OK;
    // La medición va antes de armar la nota: el orden de evaluación de los argumentos no está definido.
    const Timings reading = measure(sizes.warmup, sizes.repetitions, [&] {
        readCode = ce_selections(engine, id, out.data(), out.size(), &count, &primary);
    });
    report.row("leer las selecciones (ce_selections)", sizes.repetitions, reading,
               std::to_string(count) + " cursores, " + std::to_string(count * sizeof(CESelection))
                   + " bytes por llamada (ce_set_selections=" + std::to_string(setCode) + ", ce_selections="
                   + std::to_string(readCode) + ")");
    ce_destroy(engine);
}
#endif

} // namespace

int main(int argc, char **argv)
{
    bool quick = false;
    std::FILE *out = stdout;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--quick"))
            quick = true;
        else if (!std::strcmp(argv[i], "--out") && i + 1 < argc)
            out = std::fopen(argv[++i], "w");
    }
    if (!out)
        return 1;

    // Con --quick solo se comprueba que todo se ejecuta; los tamaños y repeticiones son mínimos.
    const Sizes sizes = quick ? Sizes{2000, 50, 50, 5000, 400, 500, 3, 1, 3, 100, 200, 5, 2}
                              : Sizes{100000, 1000, 1000, 200000, 50000, 50000, 20, 10, 100, 1000, 10000, 20, 100};

    utsname system{};
    uname(&system);
    std::fprintf(out, "## Rendimiento del motor\n\n");
    std::fprintf(out, "- Versión: %s\n- Sistema: %s %s (%s)\n- Compilador: %s\n", editor::version::display(),
                 system.sysname, system.release, system.machine, __VERSION__);
#ifdef NDEBUG
    std::fprintf(out, "- Compilación: optimizada (NDEBUG)\n");
#else
    std::fprintf(out, "- Compilación: **sin optimizar**: estos números no valen\n");
#endif
    std::fprintf(out, "- Muestras: %d de calentamiento y %d medidas por operación repetible%s\n", sizes.warmup,
                 sizes.repetitions, quick ? " (modo --quick: tamaños mínimos)" : "");

    Report report{out};
    manyLinesManyCursors(report, sizes);
    manyInsertionsAndBreaks(report, sizes);
    oneHugeLine(report, sizes);
    emmetExpansion(report, sizes);
    pathIndex(report, sizes);
    denseSearch(report, sizes);
    backgroundCount(report, sizes);
#ifdef EDITOR_HAVE_C_API
    bridgeCrossing(report, sizes);
#endif
    if (out != stdout)
        std::fclose(out);
    return 0;
}

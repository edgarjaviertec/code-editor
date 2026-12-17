import AppKit

/// Pruebas de la vista de texto sin ventana visible. Sin XCTest, que no viene con
/// las herramientas de línea de órdenes.
@main
struct MacTextTests {
    static var failures = 0

    static func check(_ condition: Bool, _ what: String, line: Int = #line) {
        if !condition {
            failures += 1
            print("MacTextTests.swift:\(line): \(what)")
        }
    }

    static func main() throws {
        _ = NSApplication.shared
        let engine = try Engine()
        let id = try engine.newDocument("")
        let view = CodeCanvasView(engine: engine, document: id)
        let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 400, height: 200),
                              styleMask: [.titled], backing: .buffered, defer: false)
        window.isReleasedWhenClosed = false
        let scroll = NSScrollView(frame: NSRect(x: 0, y: 0, width: 400, height: 200))
        scroll.hasVerticalScroller = true
        scroll.documentView = view
        window.contentView = scroll
        window.makeFirstResponder(view)
        view.pasteboard = NSPasteboard.withUniqueName()
        defer { view.pasteboard.releaseGlobally() }

        let none = NSRange(location: NSNotFound, length: 0)
        func text() throws -> String {
            try engine.lines(0, count: engine.lineCount(of: id), in: id).joined(separator: "\n")
        }
        func command(_ name: String) { view.doCommand(by: NSSelectorFromString(name)) }
        func type(_ string: String) { view.insertText(string, replacementRange: none) }
        func clear() {
            view.selectAll(nil)
            command("deleteBackward:")
        }

        // ñ, un emoji de varios puntos de código y un acento combinado.
        let family = "👩‍👩‍👧"
        let accented = "e\u{301}"
        type("ñ" + family + accented)
        check(try text() == "ñ" + family + accented, "escritura")
        command("deleteBackward:")
        check(try text() == "ñ" + family, "el acento combinado se borra entero")
        command("moveLeft:")
        check(view.selectedRange().location == 1, "la flecha salta el emoji entero")
        command("deleteForward:")
        check(try text() == "ñ", "suprimir el emoji entero")

        // Un índice dentro de un par sustituto pasa a una frontera.
        check(TextLayout("a😀").column(utf16: 2) == 1, "par sustituto en la línea")
        check(try engine.position(utf16: 1, in: id).column == 2, "frontera tras la ñ")

        // Composición: se ve, pero no llega al motor hasta confirmarse.
        clear()
        type("ab")
        command("moveLeft:")
        view.setMarkedText("´", selectedRange: NSRange(location: 1, length: 0), replacementRange: none)
        check(view.hasMarkedText(), "hay composición")
        check(try text() == "ab", "la composición no llega al motor")
        check(view.markedRange() == NSRange(location: 1, length: 1), "rango marcado")
        check(view.selectedRange() == NSRange(location: 2, length: 0), "cursor en la composición")
        let whole = view.attributedSubstring(forProposedRange: NSRange(location: 0, length: 9), actualRange: nil)
        check(whole?.string == "a´b", "subcadena con la composición: \(whole?.string ?? "nil")")
        view.setMarkedText("", selectedRange: NSRange(location: 0, length: 0), replacementRange: none)
        check(!view.hasMarkedText(), "composición cancelada")
        check(try text() == "ab", "cancelar no cambia el texto")
        view.setMarkedText("´", selectedRange: NSRange(location: 1, length: 0), replacementRange: none)
        view.insertText("á", replacementRange: none)
        check(try text() == "aáb", "composición confirmada")

        // Lo que hace el acento por pulsación larga: sustituir un rango.
        view.insertText("à", replacementRange: NSRange(location: 1, length: 1))
        check(try text() == "aàb", "sustitución de un rango")

        // Edición al final, líneas y deshacer.
        clear()
        type("uno dos")
        command("insertNewline:")
        type("tres")
        check(try text() == "uno dos\ntres", "dos líneas")
        command("moveToBeginningOfDocument:")
        command("moveWordRight:")
        check(view.selectedRange().location == 3, "fin de la primera palabra")
        command("moveWordRightAndModifySelection:")
        check(view.selectedRange() == NSRange(location: 3, length: 4), "selección por palabra")
        command("moveToEndOfDocument:")
        command("deleteWordBackward:")
        check(try text() == "uno dos\n", "borrar palabra")
        view.undo(nil)
        check(try text() == "uno dos\ntres", "deshacer")
        view.redo(nil)
        check(try text() == "uno dos\n", "rehacer")

        // Portapapeles.
        view.selectAll(nil)
        view.copy(nil)
        command("moveToEndOfDocument:")
        view.paste(nil)
        check(try text() == "uno dos\nuno dos\n", "copiar y pegar")
        view.selectAll(nil)
        view.cut(nil)
        check(try text() == "", "cortar")

        // Clic y arrastre, con la misma geometría con la que se dibuja.
        type("hola mundo")
        command("insertNewline:")
        type("adiós")
        let firstRect = view.firstRect(forCharacterRange: NSRange(location: 5, length: 1), actualRange: nil)
        check(firstRect.height == TextLayout.lineHeight && firstRect.width > 1, "rectángulo del carácter")
        let inside = NSPoint(x: firstRect.minX + 1, y: firstRect.midY)
        check(view.characterIndex(for: inside) == 5, "clic sobre la m")
        func mouse(_ type: NSEvent.EventType, at screen: NSPoint) -> NSEvent {
            NSEvent.mouseEvent(with: type, location: window.convertPoint(fromScreen: screen),
                               modifierFlags: [], timestamp: 0, windowNumber: window.windowNumber,
                               context: nil, eventNumber: 0, clickCount: 1, pressure: 1)!
        }
        view.mouseDown(with: mouse(.leftMouseDown, at: inside))
        view.mouseDragged(with: mouse(.leftMouseDragged, at: NSPoint(x: inside.x + 500, y: inside.y)))
        check(view.selectedRange() == NSRange(location: 5, length: 5), "arrastre hasta el final")

        // Archivo grande: desplazarse no copia todo el documento.
        let big = try engine.newDocument(String(repeating: "línea\n", count: 100_000))
        let tall = CodeCanvasView(engine: engine, document: big)
        scroll.documentView = tall
        let before = engine.linesCopied
        for top in [0, 500_000, 1_000_000] {
            tall.scroll(NSPoint(x: 0, y: top))
            let visible = tall.visibleRect
            guard let bitmap = tall.bitmapImageRepForCachingDisplay(in: visible) else { continue }
            tall.cacheDisplay(in: visible, to: bitmap)
        }
        let copied = engine.linesCopied - before
        check(copied > 0 && copied < 200, "líneas copiadas: \(copied)")
        check(tall.visibleRect.minY > 900_000, "desplazamiento")
        tall.doCommand(by: NSSelectorFromString("moveToEndOfDocument:"))
        check(tall.visibleRect.maxY >= tall.frame.height - 20, "el cursor final queda a la vista")

        // Una línea más ancha que la vista desplaza en horizontal.
        let wide = try engine.newDocument(String(repeating: "x", count: 500))
        let long = CodeCanvasView(engine: engine, document: wide)
        scroll.documentView = long
        long.doCommand(by: NSSelectorFromString("moveToEndOfLine:"))
        check(long.visibleRect.minX > 1000, "desplazamiento horizontal: \(long.visibleRect.minX)")
        long.doCommand(by: NSSelectorFromString("moveToBeginningOfLine:"))
        check(long.visibleRect.minX < 1, "vuelta al principio de la línea")

        if failures > 0 { exit(1) }
    }
}

import Foundation

/// Una fila lógica tal como se ve: una línea o, con algo plegado, los trozos a la vista unidos por marcadores.
/// Las columnas son bytes UTF-8 de «text».
struct ViewLine {
    struct Piece {
        let column: Int
        let line: Int
        let from: Int
        let to: Int
    }
    struct Marker {
        let column: Int
        let length: Int
        let anchor: TextPosition
    }
    let first: Int
    let last: Int
    var text: String
    let pieces: [Piece]
    let markers: [Marker]

    /// Sin nada plegado, las columnas son las de la línea.
    init(line: Int, text: String) {
        first = line
        last = line
        self.text = text
        pieces = []
        markers = []
    }

    init(pieces: [Piece], markers: [Marker], text: String) {
        first = pieces[0].line
        last = pieces[pieces.count - 1].line
        self.text = text
        self.pieces = pieces
        self.markers = markers
    }

    /// La columna donde se ve una posición; una escondida cae en su marcador.
    func column(_ position: TextPosition) -> Int {
        if pieces.isEmpty { return position.column }
        for (index, piece) in pieces.enumerated() {
            if position.line == piece.line && position.column >= piece.from && position.column <= piece.to {
                return piece.column + position.column - piece.from
            }
            if index < markers.count && TextPosition(line: piece.line, column: piece.to) < position
                && position < TextPosition(line: pieces[index + 1].line, column: pieces[index + 1].from) {
                return markers[index].column
            }
        }
        return position < TextPosition(line: pieces[0].line, column: pieces[0].from) ? 0 : text.utf8.count
    }

    /// La posición de una columna; dentro del marcador, el borde de lo plegado más cercano.
    func position(_ column: Int) -> TextPosition {
        if pieces.isEmpty { return TextPosition(line: first, column: column) }
        for (index, piece) in pieces.enumerated() {
            let end = piece.column + piece.to - piece.from
            if column <= end { return TextPosition(line: piece.line, column: piece.from + max(0, column - piece.column)) }
            if index < markers.count && column < pieces[index + 1].column {
                if column - end <= pieces[index + 1].column - column {
                    return TextPosition(line: piece.line, column: piece.to)
                }
                return TextPosition(line: pieces[index + 1].line, column: pieces[index + 1].from)
            }
        }
        let tail = pieces[pieces.count - 1]
        return TextPosition(line: tail.line, column: tail.to)
    }
}

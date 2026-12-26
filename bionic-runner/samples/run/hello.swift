// 実行モード用のサンプル:  /run hello.swift run
// 自作の小さな処理系で動く (Apple の Swift の一部の書き方だけ)
struct Item {
    let name: String
    var price: Int
}
enum Size: String, CaseIterable { case small = "小", medium = "中", large = "大" }

let a = "a"
print(a)
let squares = (1...5).map { $0 * $0 }
print(squares.map(String.init).joined(separator: " "))
var items = [Item(name: "りんご", price: 120), Item(name: "みかん", price: 80)]
items[1].price += 20
for item in items.sorted(by: { $0.price < $1.price }) {
    print("\(item.name): \(item.price) 円")
}
print(Size.allCases.map { $0.rawValue }.joined(separator: "・"))
print("名前を入れてください: ", terminator: "")
if let name = readLine(), !name.isEmpty {
    print("こんにちは、\(name) さん")
}

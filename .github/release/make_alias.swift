// Makes a Finder alias: swift make_alias.swift <folder> <alias file>
// Unlike a symlink, an alias to a folder inside a home folder opens that folder in the home of whoever
// is logged in, so one made on the build machine works on every Mac.
import Foundation

let args = CommandLine.arguments
let data = try URL(fileURLWithPath: args[1]).bookmarkData(options: .suitableForBookmarkFile,
                                                         includingResourceValuesForKeys: nil, relativeTo: nil)
try URL.writeBookmarkData(data, to: URL(fileURLWithPath: args[2]))

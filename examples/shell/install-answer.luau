fs.begin()
fs.write("answer.luau", [[local answer: number = 40
answer += 2
fs.begin()
fs.write("result", tostring(answer))
fs.seal()
print(answer)
]])
fs.seal()

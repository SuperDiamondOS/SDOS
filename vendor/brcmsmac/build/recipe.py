def prepare(b):
    b.run(['python3', 'vendor/brcmsmac/sdos/extract_lcn.py', 'build/vendor/brcmsmac'])
    return [], []

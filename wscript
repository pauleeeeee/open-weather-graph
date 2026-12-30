#
# Default Pebble build rules, plus one step: src/config.html (the bundled settings page) is also
# embedded into PebbleKit JS as src/pkjs/config_page.js, so older phone apps that don't support
# "configPage" can open the same page as a data: URL.
#
import json
import os.path

top = '.'
out = 'build'


def options(ctx):
    ctx.load('pebble_sdk')


def configure(ctx):
    ctx.load('pebble_sdk')


def check_page_script(ctx, html):
    # A syntax error in the settings page's script leaves the page blank and unusable with no other
    # sign, so parse it with node (when available) and fail the build instead.
    import shutil
    import subprocess
    node = shutil.which('node')
    start, end = html.rfind('<script>'), html.rfind('</script>')
    if node is None or start < 0 or end < start:
        return
    check = 'try { new Function(require("fs").readFileSync(0, "utf8")); } ' \
            'catch (e) { console.error(e.message); process.exit(1); }'
    result = subprocess.run([node, '-e', check], input=html[start + 8:end].encode('utf-8'),
                            capture_output=True)
    if result.returncode != 0:
        ctx.fatal('src/config.html script: ' + result.stderr.decode('utf-8', 'replace').strip())


def generate_config_page(ctx):
    html = ctx.path.find_node('src/config.html')
    if html is None:
        return
    check_page_script(ctx, html.read())
    page = ctx.path.make_node('src/pkjs/config_page.js')
    page.write('// Generated from src/config.html by wscript. Do not edit.\n'
               'module.exports = ' + json.dumps(html.read()) + ';\n')


def build(ctx):
    ctx.load('pebble_sdk')
    generate_config_page(ctx)

    build_worker = os.path.exists('worker_src')
    binaries = []

    cached_env = ctx.env
    for platform in ctx.env.TARGET_PLATFORMS:
        ctx.env = ctx.all_envs[platform]
        ctx.set_group(ctx.env.PLATFORM_NAME)
        app_elf = '{}/pebble-app.elf'.format(ctx.env.BUILD_DIR)
        ctx.pbl_build(source=ctx.path.ant_glob('src/c/**/*.c'), target=app_elf, bin_type='app')

        if build_worker:
            worker_elf = '{}/pebble-worker.elf'.format(ctx.env.BUILD_DIR)
            binaries.append({'platform': platform, 'app_elf': app_elf, 'worker_elf': worker_elf})
            ctx.pbl_build(source=ctx.path.ant_glob('worker_src/c/**/*.c'),
                          target=worker_elf,
                          bin_type='worker')
        else:
            binaries.append({'platform': platform, 'app_elf': app_elf})
    ctx.env = cached_env

    ctx.set_group('bundle')
    ctx.pbl_bundle(binaries=binaries,
                   js=ctx.path.ant_glob(['src/pkjs/**/*.js',
                                         'src/pkjs/**/*.json',
                                         'src/common/**/*.js']),
                   js_entry_file='src/pkjs/index.js')

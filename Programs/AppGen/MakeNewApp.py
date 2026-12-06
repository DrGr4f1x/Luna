'''
Copyright (c) Microsoft. All rights reserved.
This code is licensed under the MIT License (MIT).
THIS CODE IS PROVIDED *AS IS* WITHOUT WARRANTY OF
ANY KIND, EITHER EXPRESS OR IMPLIED, INCLUDING ANY
IMPLIED WARRANTIES OF FITNESS FOR A PARTICULAR
PURPOSE, MERCHANTABILITY, OR NON-INFRINGEMENT.

Developed by Minigraph

Author:  James Stanard
'''

import os
import re
import sys
import shutil
from glob import glob
from uuid import uuid4

APPS_FOLDER = "./Apps"
TEMPLATES_FOLDER = "./Programs/AppGen/Templates"
SOLUTION_FILE = "./Luna.slnx"
DEFAULT_SOLUTION_FOLDER = "/Apps/"
SHADER_COMPILER_PROJECT = "Tools/ShaderCompiler/ShaderCompiler.csproj"

def copy_template_file(filename, project, guid):
    '''Copies one template file and replaces templated values'''
    template_filename = os.path.join(TEMPLATES_FOLDER, filename)
    output_filename = os.path.join(APPS_FOLDER, project)
    output_filename = os.path.join(output_filename, filename)
    output_filename = output_filename.replace('TEMPLATE', project)
    with open(template_filename, 'r', encoding='utf-8') as infile:
        with open(output_filename, 'w', encoding='utf-8') as outfile:
            contents = infile.read()
            contents = contents.replace('TEMPLATE_GUID', guid)
            contents = contents.replace('TEMPLATE_NAME', project)
            contents = contents.replace('TEMPLATE', project)
            outfile.write(contents)

def copy_app_template(project, guid):
    '''Instantiates a new solution from a template'''
    copy_template_file('Stdafx.h', project, guid)
    copy_template_file('Stdafx.cpp', project, guid)
    copy_template_file('TEMPLATEApp.h', project, guid)
    copy_template_file('TEMPLATEApp.cpp', project, guid)
    copy_template_file('Main.cpp', project, guid)
    copy_template_file('LunaShaderCfg.targets', project, guid)
    copy_template_file('LunaShaderCfg.xml', project, guid)
    copy_template_file('TEMPLATE.vcxproj', project, guid)
    copy_template_file('TEMPLATE.vcxproj.filters', project, guid)
    copy_template_file('packages.config', project, guid)
    copy_template_file('Shaders\\shaders.cfg', project, guid)
    copy_template_file('Shaders\\SamplePS.hlsl', project, guid)
    copy_template_file('Shaders\\SampleVS.hlsl', project, guid)

def normalize_solution_folder(folder):
    '''Turns a folder argument into a solution folder name of the form "/A/B/".
    A relative folder is placed under /Apps/, so "SaschaWillems" becomes "/Apps/SaschaWillems/".
    A folder starting with a slash is used as given, so "/Experiments" becomes "/Experiments/".'''
    folder = folder.replace('\\', '/')
    parts = [part for part in folder.split('/') if part]
    if not folder.startswith('/') and (not parts or parts[0].lower() != 'apps'):
        parts.insert(0, 'Apps')
    if not parts:
        return None
    for part in parts:
        if re.search(r'[<>&"]', part):
            return None
    return '/' + '/'.join(parts) + '/'

def find_solution_folder(contents, folder):
    '''Returns the match for a folder element in the solution, or None.  Group 1 is the
    folder's contents, or None if the folder is an empty self-closing element.'''
    return re.search(
        r'^  <Folder Name="{0}"(?:\s*/>|>[^\n]*\n(.*?)^  </Folder>)'.format(re.escape(folder)),
        contents, re.MULTILINE | re.DOTALL)

def insert_solution_folder(contents, folder, folder_body, newline):
    '''Inserts a new folder element, keeping the folders in alphabetical order.'''
    insert_pos = None
    last_folder_end = None
    for folder_match in re.finditer(r'^  <Folder Name="([^"]*)"(?:\s*/>|>.*?^  </Folder>)[^\n]*\n',
                                    contents, re.MULTILINE | re.DOTALL):
        if folder_match.group(1).lower() > folder.lower():
            insert_pos = folder_match.start()
            break
        last_folder_end = folder_match.end()
    if insert_pos is None:
        if last_folder_end is not None:
            insert_pos = last_folder_end
        else:
            # No folders at all; put the folder before the first top-level project, or the end of the solution
            first_project = re.search(r'^  <Project ', contents, re.MULTILINE)
            insert_pos = first_project.start() if first_project else contents.rfind('</Solution>')
            if insert_pos < 0:
                return None

    if folder_body:
        folder_entry = '  <Folder Name="{0}">'.format(folder) + newline + folder_body + '  </Folder>' + newline
    else:
        folder_entry = '  <Folder Name="{0}" />'.format(folder) + newline
    return contents[:insert_pos] + folder_entry + contents[insert_pos:]

def add_project_to_solution(project, guid, solution_folder):
    '''Adds the new app's vcxproj to a folder of Luna.slnx, in alphabetical order, with a
    build dependency on the ShaderCompiler.  Missing folders (and their parent folders) are
    created.  The file is edited as text so that the existing formatting and line endings
    are preserved.'''
    with open(SOLUTION_FILE, 'r', encoding='utf-8', newline='') as infile:
        contents = infile.read()

    newline = '\r\n' if '\r\n' in contents else '\n'
    project_path = 'Apps/{0}/{0}.vcxproj'.format(project)

    if 'Path="{0}"'.format(project_path) in contents:
        print('{0} is already in {1}'.format(project_path, SOLUTION_FILE))
        return

    project_entry = (
        '    <Project Path="{0}" Id="{1}">'.format(project_path, guid.lower()) + newline +
        '      <BuildDependency Project="{0}" />'.format(SHADER_COMPILER_PROJECT) + newline +
        '    </Project>' + newline)

    folder_match = find_solution_folder(contents, solution_folder)

    if folder_match and folder_match.group(1) is not None:
        # Insert before the first project that sorts after the new one, else at the end of the folder
        insert_pos = folder_match.end(1)
        folder_start = folder_match.start(1)
        for project_match in re.finditer(r'^    <Project Path="([^"]*)"', folder_match.group(1), re.MULTILINE):
            if project_match.group(1).lower() > project_path.lower():
                insert_pos = folder_start + project_match.start()
                break
        contents = contents[:insert_pos] + project_entry + contents[insert_pos:]
    else:
        if folder_match:
            # The folder exists but is empty (self-closing); replace it with one holding the project
            contents = contents[:folder_match.start()] + contents[folder_match.end():].lstrip('\r\n')
        else:
            # Create any missing parent folders first, as Visual Studio does
            parts = solution_folder.strip('/').split('/')
            for i in range(1, len(parts)):
                parent = '/' + '/'.join(parts[:i]) + '/'
                if not find_solution_folder(contents, parent):
                    contents = insert_solution_folder(contents, parent, None, newline)
                    if contents is None:
                        break
        if contents is not None:
            contents = insert_solution_folder(contents, solution_folder, project_entry, newline)
        if contents is None:
            print('Could not find </Solution> in {0}; add {1} to the solution manually'.format(SOLUTION_FILE, project_path))
            return

    with open(SOLUTION_FILE, 'w', encoding='utf-8', newline='') as outfile:
        outfile.write(contents)

    print('Added {0} to solution folder {1} in {2}'.format(project_path, solution_folder, SOLUTION_FILE))

def create_project():
    if len(sys.argv) not in (2, 3):
        print('Usage:  {0} <ProjectName> [SolutionFolder]'.format(sys.argv[0]))
        print('  SolutionFolder defaults to {0}.  A relative folder such as "SaschaWillems" goes under /Apps/;'.format(DEFAULT_SOLUTION_FOLDER))
        print('  a folder starting with "/" is used as given.')
        return

    project_name = sys.argv[1]
    solution_folder = DEFAULT_SOLUTION_FOLDER
    if len(sys.argv) == 3:
        solution_folder = normalize_solution_folder(sys.argv[2])
        if solution_folder is None:
            print('Invalid solution folder: {0}'.format(sys.argv[2]))
            return

    folder_contents = set(os.listdir())
    app_folder_contents = set(os.listdir(APPS_FOLDER))
    expected_contents = set(['README.md', 'Apps', 'Engine', 'External', 'Programs'])
    if not expected_contents.issubset(folder_contents):
        print('Run this script from the root of Luna')
    elif project_name in app_folder_contents:
        print('Project already exists')
    else:
        new_app_dir = os.path.join(APPS_FOLDER, project_name)
        os.mkdir(new_app_dir)
        new_app_shaders_dir = os.path.join(APPS_FOLDER, project_name + '\\Shaders')
        os.mkdir(new_app_shaders_dir)
        guid = str(uuid4()).upper()
        copy_app_template(project_name, guid)
        add_project_to_solution(project_name, guid, solution_folder)
        

if __name__ == "__main__":
    create_project()
